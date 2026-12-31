#ifndef CARTOS_HOST_H
#define CARTOS_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * CartOS Host Core (L3) — Minimal Public Interface Skeleton (v0.2 Draft)
 *
 * Cartridge-style microkernel host runtime for ESP32, embedded Linux, and
 * desktop simulators. Completely display- and domain-agnostic at the core.
 *
 * Design invariants:
 *   1. Host owns the main event loop; the cartridge runner (VM / native) is
 *      a passive embeddable engine driven via bounded non-blocking steps
 *      with both instruction budget and monotonic wall-clock deadline.
 *   2. Native engines (UI, reader, audio, sensors, protocols) register on
 *      the Host Capability Bus, never owned by a transient VM instance.
 *   3. Control plane (small events & UI patches) crosses the guest boundary;
 *      data plane (surfaces / blobs) stays in Host RAM/PSRAM via handles.
 *   4. Async workers NEVER create CART_SCOPE_APP handles directly; they
 *      transfer resource ownership into cart_complete_async() so Host binds
 *      the handle atomically under matching app_gen or frees it exactly once.
 *   5. Cartridge startup (CART_EV_APP_START) is an explicit Host lifecycle
 *      state driven to completion BEFORE any retained system events are
 *      popped from the FIFO queue.
 *   6. Accepted svc_start requests pre-reserve a dedicated async completion
 *      slot (separate from the general FIFO queue), guaranteeing exactly one
 *      terminal delivery within the same app_gen even if the FIFO is full.
 * ========================================================================= */

typedef struct cart_host cart_host_t;

typedef enum {
    CART_OK            =  0,
    CART_ERR_INVALID   = -1,
    CART_ERR_NOMEM     = -2,
    CART_ERR_NOT_FOUND = -3,
    CART_ERR_BUSY      = -4,
    CART_ERR_DENIED    = -5,
    CART_ERR_OVERFLOW  = -6,
    CART_ERR_IO        = -7,
    CART_ERR_VERSION   = -8,
    CART_ERR_STALE     = -9,  /* app_gen mismatch, cancelled, or duplicate completion */
    CART_ERR_FAULT     = -10
} cart_err_t;

/* =========================================================================
 * 1. Host Core Minimal System HAL
 *    Only primitives required by the host core itself (memory, monotonic clock,
 *    event-queue/async-table synchronization). Board peripherals (EPD/OLED/LCD,
 *    touch, audio, storage, network) are injected directly into L2 modules.
 * ========================================================================= */
typedef struct {
    void *ctx;
    void    *(*alloc_fn)(void *ctx, size_t size);
    void     (*free_fn)(void *ctx, void *ptr);
    uint64_t (*now_us)(void *ctx);       /* strictly monotonic clock in microseconds */
    void     (*lock_fn)(void *ctx);      /* protects cross-thread queues & async slots */
    void     (*unlock_fn)(void *ctx);
    void     (*wake_host_fn)(void *ctx); /* optional: wake sleeping host main loop */
} cart_sys_hal_t;

/* =========================================================================
 * 2. Generational Handle Table & Zero-Copy Surface / Blob Descriptors
 *    Encoding: upper 16 bits = generation (non-zero), lower 16 bits = slot.
 *    Prevents use-after-free and type confusion across the sandbox boundary.
 * ========================================================================= */
typedef uint32_t cart_handle_t;
#define CART_HANDLE_INVALID ((cart_handle_t)0u)

typedef enum {
    CART_SCOPE_APP    = 0, /* owned by active foreground cartridge; reaped on eject */
    CART_SCOPE_SYSTEM = 1  /* owned by host/service; survives cartridge switches */
} cart_scope_t;

/* Built-in cross-module handle types; domain modules allocate from CART_TYPE_USER */
enum {
    CART_TYPE_NONE    = 0,
    CART_TYPE_SURFACE = 1, /* cart_surface_desc_t: engine -> UI zero-copy frame */
    CART_TYPE_BLOB    = 2, /* cart_blob_desc_t: host read-only buffer for blob_read */
    CART_TYPE_USER    = 0x0100
};

typedef void (*cart_handle_dtor_fn)(void *ptr, void *dtor_ctx);

/* Threading rule:
 *   - CART_SCOPE_APP handles MUST ONLY be created on the Host main-loop thread
 *     (inside call_sync or internally by Host when publishing an async result).
 *   - Background worker threads MUST NOT call cart_handle_create(..., CART_SCOPE_APP, ...);
 *     they MUST attach a cart_async_resource_t to cart_complete_async() instead. */
cart_handle_t cart_handle_create(cart_host_t *host,
                                 uint16_t type_id,
                                 cart_scope_t scope,
                                 void *ptr,
                                 cart_handle_dtor_fn dtor,
                                 void *dtor_ctx);

/* Validates both generation and expected_type_id; returns NULL on mismatch. */
void      *cart_handle_get(cart_host_t *host,
                           cart_handle_t h,
                           uint16_t expected_type_id);
cart_err_t cart_handle_release(cart_host_t *host, cart_handle_t h);

/* Zero-copy data plane shared between any rendering engine and UI backend. */
typedef enum {
    CART_PIX_I1       = 1, /* 1-bit monochrome (MSB first) */
    CART_PIX_I4       = 2, /* 4-bit 16-level grayscale */
    CART_PIX_L8       = 3, /* 8-bit grayscale */
    CART_PIX_RGB565   = 4, /* 16-bit color (LCD / OLED / desktop) */
    CART_PIX_RGBA8888 = 5  /* 32-bit color with alpha (Linux / desktop) */
} cart_pixel_fmt_t;

/* Display-agnostic refresh semantics:
 *   - E-Ink backends map this to waveform policy (A2/DU, GC16/GL16, full clear).
 *   - OLED/LCD backends map this to frame pacing / power mode or ignore. */
typedef enum {
    CART_REFRESH_AUTO    = 0,
    CART_REFRESH_FAST    = 1, /* prioritize low latency / partial mono update */
    CART_REFRESH_QUALITY = 2, /* prioritize visual fidelity / full grayscale */
    CART_REFRESH_FULL    = 3  /* full redraw / ghosting clear */
} cart_refresh_hint_t;

typedef struct {
    uint16_t            width;
    uint16_t            height;
    uint16_t            stride; /* row stride in bytes */
    cart_pixel_fmt_t    fmt;
    cart_refresh_hint_t refresh_hint;
    const uint8_t      *pixels; /* stays in Host RAM/PSRAM; never copied to VM */
} cart_surface_desc_t;

/* Read-only host buffer exposed to cartridges via CART_TYPE_BLOB + blob_read(). */
typedef struct {
    const uint8_t *data;
    uint32_t       len;
} cart_blob_desc_t;

/* =========================================================================
 * 3. Coalescing Event Queue & Ownership-Safe Async Completions
 * ========================================================================= */
typedef enum {
    CART_EV_APP_START  = 1, /* synthesized by Host lifecycle state (never queued) */
    CART_EV_APP_PAUSE  = 2, /* synthesized pre-eject notice under pause budget */
    CART_EV_UI         = 3, /* low-frequency semantic UI event (click/page/etc.) */
    CART_EV_ASYNC_DONE = 4, /* published from pre-reserved async completion slot */
    CART_EV_SERVICE    = 5, /* async service state update (audio/sensor/net) */
    CART_EV_KEY        = 6, /* semantic hardware key (bezel/volume/dpad/power) */
    CART_EV_TIMER      = 7  /* coalesced periodic or one-shot cartridge timer */
} cart_event_type_t;

/* Special target_app_gen value: event survives cartridge switches and is
 * delivered to the active cartridge only AFTER CART_EV_APP_START completes. */
#define CART_APP_GEN_SYSTEM   ((uint32_t)0u)

#define CART_APP_ID_MAX       32u /* including NUL terminator */
#define CART_EVENT_INLINE_MAX 64u
#define CART_LAUNCH_ARGS_MAX  CART_EVENT_INLINE_MAX

/* Bitflags for cart_event_t.flags */
enum {
    CART_EV_FLAG_NONE         = 0u,
    CART_EV_FLAG_PAYLOAD_BLOB = 1u << 0 /* extended payload carried in ev.handle (CART_TYPE_BLOB) */
};

/* 92 bytes, 4-byte aligned, zero implicit padding on both RV32IM ILP32 and LP64. */
typedef struct {
    uint16_t      type;
    uint16_t      source_svc_id;  /* 0 for host system events */
    uint32_t      target_app_gen; /* 0 = system-retained; non-zero = bound to app_gen */
    uint32_t      coalesce_key;   /* 0 = strict FIFO; non-zero = coalesce on (type,source_svc_id,target_app_gen,coalesce_key) */
    uint32_t      arg0;           /* node_id / req_id / key_code / timer_id */
    int32_t       arg1;           /* status (cart_err_t) / value / flags */
    cart_handle_t handle;         /* optional materialized handle (e.g. Surface / Blob) */
    uint16_t      payload_len;    /* <= CART_EVENT_INLINE_MAX */
    uint16_t      flags;          /* CART_EV_FLAG_* */
    uint8_t       payload[CART_EVENT_INLINE_MAX];
} cart_event_t;

/* Optional resource produced by a background worker for CART_EV_ASYNC_DONE.
 * Ownership of `ptr` transfers unconditionally to cart_complete_async():
 *   - If status == CART_OK, app_gen matches active cartridge, and Handle Table
 *     has capacity, Host binds `ptr` into a CART_SCOPE_APP handle during main-loop
 *     publication and delivers it in ev.handle.
 *   - On ANY other path (stale app_gen, cancelled, duplicate, non-OK status,
 *     payload overflow, teardown before delivery, or Handle Table full), Host
 *     invokes dtor(ptr, dtor_ctx) exactly once (outside host lock) and sets
 *     ev.handle = CART_HANDLE_INVALID. Caller must never access `ptr` afterward. */
typedef struct {
    uint16_t            type_id;  /* CART_TYPE_NONE = no attached resource */
    void               *ptr;
    cart_handle_dtor_fn dtor;     /* may be NULL only for static/non-owned memory */
    void               *dtor_ctx;
} cart_async_resource_t;

/* Thread-safe: callable from UI task, audio task, or background workers.
 * - Rejects payload_len > CART_EVENT_INLINE_MAX with CART_ERR_OVERFLOW.
 * - If ev->target_app_gen != CART_APP_GEN_SYSTEM and != current app_gen,
 *   drops the event and returns CART_ERR_STALE.
 * - If ev->coalesce_key != 0, overwrites any existing queued event with the
 *   exact same (type, source_svc_id, target_app_gen, coalesce_key) tuple. */
cart_err_t cart_post_event(cart_host_t *host, const cart_event_t *ev);

/* Thread-safe: completes an async request accepted by svc_start().
 * Writes into the pre-reserved async slot (never blocked by a full FIFO queue).
 * Always consumes ownership of `resource` (if non-NULL), freeing it outside
 * host lock whenever it cannot be published to the originating app_gen. */
cart_err_t cart_complete_async(cart_host_t *host,
                               uint32_t app_gen,
                               uint32_t req_id,
                               cart_err_t status,
                               const uint8_t *payload,
                               size_t payload_len,
                               const cart_async_resource_t *resource);

/* =========================================================================
 * 4. L2 Service Registration Contract (Host Capability Bus)
 *    Static registration on MCU; optional dlopen(cart_module_init_fn) on POSIX.
 * ========================================================================= */
typedef struct {
    const char *name;     /* e.g. "ui.tree", "reader", "audio", "sensor" */
    uint16_t    version;  /* major protocol version checked by svc_bind */
    void       *ctx;

    /* Fast non-blocking call (microseconds to low milliseconds). */
    cart_err_t (*call_sync)(void *ctx,
                            cart_host_t *host,
                            uint16_t op,
                            const uint8_t *req, size_t req_len,
                            uint8_t *resp, size_t *resp_io_len);

    /* Non-blocking async dispatch: enqueue to worker and return immediately.
     * Host has already reserved an async completion slot for (app_gen, req_id).
     * If call_async returns non-CART_OK, Host immediately releases the slot
     * and the worker must NOT call cart_complete_async for that req_id. */
    cart_err_t (*call_async)(void *ctx,
                             cart_host_t *host,
                             uint32_t app_gen,
                             uint32_t req_id,
                             uint16_t op,
                             const uint8_t *req, size_t req_len);

    /* Optional: called before foreground cartridge eject (clear UI root,
     * cancel in-flight worker jobs belonging to old_app_gen, etc.). */
    void (*on_app_unload)(void *ctx, cart_host_t *host, uint32_t old_app_gen);
} cart_service_t;

cart_err_t cart_register_service(cart_host_t *host,
                                 const cart_service_t *svc,
                                 uint16_t *out_svc_id);

cart_err_t cart_bind_service(cart_host_t *host,
                             const char *name,
                             uint16_t min_ver,
                             uint16_t *out_svc_id);

/* Signal to Host that the UI backend has pending visual changes to flush. */
void     cart_host_mark_ui_dirty(cart_host_t *host);
uint32_t cart_host_app_gen(const cart_host_t *host);

/* Optional POSIX dynamic module entry symbol ("cartos_module_init"). */
typedef cart_err_t (*cart_module_init_fn)(cart_host_t *host);

/* =========================================================================
 * 5. Pluggable Cartridge Runner & Non-Blocking Cartridge Loader
 *    Phase 0: native_runner (in-process C cartridge) + mock runner for tests
 *    Phase 1: rv32vm_runner (sandboxed RV32IM interpreter executing .cart)
 * ========================================================================= */
typedef enum {
    CART_STEP_WAITING    = 0, /* event handled or guest yielded at wait_event */
    CART_STEP_BUDGET_HIT = 1, /* hit insn_budget or deadline_us; resume next pump */
    CART_STEP_EXITED     = 2, /* cartridge exited normally -> return to fallback */
    CART_STEP_FAULT      = 3  /* OOB / illegal opcode / watchdog -> kill & recover */
} cart_step_status_t;

/* Fixed host primitives exposed to cartridges (VM ecalls map directly here). */
typedef struct {
    cart_err_t (*svc_bind)(cart_host_t *host,
                           const char *name, uint16_t min_ver,
                           uint16_t *out_id);
    cart_err_t (*svc_call)(cart_host_t *host,
                           uint16_t svc_id, uint16_t op,
                           const uint8_t *req, size_t req_len,
                           uint8_t *resp, size_t *resp_io_len);
    cart_err_t (*svc_start)(cart_host_t *host,
                            uint16_t svc_id, uint16_t op,
                            const uint8_t *req, size_t req_len,
                            uint32_t *out_req_id);
    cart_err_t (*handle_drop)(cart_host_t *host, cart_handle_t h);
    /* Reads slice [offset, offset + *io_len) from a host CART_TYPE_BLOB handle.
     * On entry *io_len = dst capacity; on exit *io_len = bytes actually copied.
     * out_total_len (optional) receives the full blob byte length. */
    cart_err_t (*blob_read)(cart_host_t *host,
                            cart_handle_t blob,
                            uint32_t offset,
                            uint8_t *dst,
                            size_t *io_len,
                            uint32_t *out_total_len);
    cart_err_t (*launch_app)(cart_host_t *host,
                             const char *app_id,
                             const uint8_t *args, size_t args_len);
    void       (*log_msg)(cart_host_t *host, int level, const char *msg, size_t len);
} cart_guest_ops_t;

typedef struct {
    void *ctx;
    cart_err_t (*load)(void *ctx, const uint8_t *image, size_t image_len);
    /* Interruptible runners (RV32IM VM, mock test runner) enforce BOTH
     * insn_budget and monotonic deadline_us (0 = no wall-clock deadline).
     * Cooperative Phase 0 native C callbacks cannot be preempted mid-call
     * and must return promptly within the pump budget. */
    cart_step_status_t (*step)(void *ctx,
                               cart_host_t *host,
                               const cart_guest_ops_t *ops,
                               const cart_event_t *ev_or_null, /* NULL = resume */
                               uint32_t insn_budget,
                               uint64_t deadline_us);
    void (*unload)(void *ctx);
} cart_runner_t;

typedef enum {
    CART_LOAD_PENDING = 0, /* still loading/verifying off the main loop */
    CART_LOAD_READY   = 1, /* image buffer ready for runner.load() */
    CART_LOAD_ERROR   = 2  /* missing / IO error / bad CRC / ABI mismatch */
} cart_load_status_t;

/* Non-blocking cartridge image loader so slow SD card I/O never stalls
 * cart_host_pump(). Flash-XIP / static tables return READY on first poll.
 * Background IO loaders may call sys.wake_host_fn() when ready. */
typedef struct {
    void *ctx;
    cart_err_t (*begin_load)(void *ctx, const char *app_id, uint32_t load_id);
    cart_load_status_t (*poll_load)(void *ctx,
                                    uint32_t load_id,
                                    const uint8_t **out_buf,
                                    size_t *out_len,
                                    cart_err_t *out_err);
    void (*release_load)(void *ctx, uint32_t load_id, const uint8_t *buf);
} cart_app_loader_t;

/* =========================================================================
 * 6. Host Lifecycle, Deferred Cartridge Switching & Non-Blocking Pump
 * ========================================================================= */
typedef struct {
    cart_sys_hal_t    sys;
    cart_runner_t     runner;
    cart_app_loader_t loader;
    const char       *fallback_app_id;      /* e.g. "launcher" (prefer Flash-XIP) */
    uint32_t          event_wall_timeout_ms;/* wall-clock cap from first dispatch to WAITING (e.g. 300) */
    uint32_t          event_exec_timeout_ms;/* optional cumulative exec cap (0 = disabled, e.g. 100) */
    uint32_t          pause_budget_insns;   /* bounded instructions for CART_EV_APP_PAUSE (e.g. 20000) */
    uint32_t          pause_wall_timeout_ms;/* wall-clock cap for CART_EV_APP_PAUSE (e.g. 30) */
    uint32_t          event_queue_cap;      /* 0 = default (e.g. 64) */
    uint32_t          async_table_cap;      /* 0 = default (e.g. 16); pre-reserved async slots */
    uint32_t          handle_table_cap;     /* 0 = default (e.g. 256) */
} cart_host_cfg_t;

cart_host_t *cart_host_create(const cart_host_cfg_t *cfg);
void         cart_host_destroy(cart_host_t *host);

/* Requests switching the foreground cartridge.
 * - Synchronously validates and deep-copies app_id (< CART_APP_ID_MAX) and
 *   args (<= CART_LAUNCH_ARGS_MAX) into Host storage BEFORE returning, so the
 *   caller may immediately overwrite or free its buffers.
 * - Returns CART_ERR_OVERFLOW if app_id or args exceeds limits without
 *   altering current or pending state.
 * - Returns CART_ERR_BUSY if a non-fault switch is already pending.
 * - Actual eject/load is deferred safely to cart_host_pump(). */
cart_err_t   cart_host_request_switch(cart_host_t *host,
                                      const char *app_id,
                                      const uint8_t *args,
                                      size_t args_len);

typedef struct {
    bool did_work;     /* executed a lifecycle step, event, or continuation slice */
    bool needs_more;   /* Host has immediately runnable work (pending switch, START/PAUSE,
                        * unfinished BUDGET_HIT slice, ready async slot, or queued event) */
    bool waiting_load; /* waiting on async cartridge IO loader (no CPU spin needed) */
    bool ui_dirty;     /* UI backend marked dirty during this pump cycle */
    bool fault_halted; /* fallback cartridge itself failed/faulted; BSP should show recovery UI */
} cart_pump_result_t;

/* Non-blocking main-loop entry point. Call from LVGL timer, FreeRTOS UI task,
 * or desktop SDL loop. Passes monotonic deadline = now_us() + max_time_us
 * (when max_time_us > 0) into interruptible runners. */
cart_pump_result_t cart_host_pump(cart_host_t *host,
                                  uint32_t insn_budget,
                                  uint32_t max_time_us);

#ifdef __cplusplus
}
#endif

#endif /* CARTOS_HOST_H */
