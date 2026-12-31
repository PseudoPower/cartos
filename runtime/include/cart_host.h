#ifndef CARTOS_HOST_H
#define CARTOS_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * CartOS Host Core (L3) — Minimal Public Interface Skeleton (v0.1 Draft)
 *
 * Cartridge-style microkernel host runtime for ESP32, embedded Linux, and
 * desktop simulators. Completely display- and domain-agnostic at the core.
 *
 * Design invariants:
 *   1. Host owns the main event loop; the cartridge runner (VM / native) is
 *      a passive embeddable engine driven via bounded non-blocking steps.
 *   2. Native engines (UI, reader, audio, sensors, protocols) register on
 *      the Host Capability Bus, never owned by a transient VM instance.
 *   3. Control plane (small events & UI patches) crosses the guest boundary;
 *      data plane (framebuffers / bitmaps) stays in Host RAM/PSRAM via handles.
 *   4. App-scoped handles are unconditionally reaped on cartridge eject/fault;
 *      system-scoped services (e.g. background MP3 playback) survive switches.
 *   5. Same ABI runs on Phase 0 native_runner and Phase 1 RV32IM VM runner.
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
    CART_ERR_FAULT     = -9
} cart_err_t;

/* =========================================================================
 * 1. Host Core Minimal System HAL
 *    Only primitives required by the host core itself (memory, monotonic clock,
 *    event-queue synchronization). Board peripherals (EPD/OLED/LCD, touch,
 *    audio, storage, network) are injected directly into their L2 modules.
 * ========================================================================= */
typedef struct {
    void *ctx;
    void    *(*alloc_fn)(void *ctx, size_t size);
    void     (*free_fn)(void *ctx, void *ptr);
    uint64_t (*now_us)(void *ctx);
    void     (*lock_fn)(void *ctx);      /* protects cross-thread event queue */
    void     (*unlock_fn)(void *ctx);
    void     (*wake_host_fn)(void *ctx); /* optional: wake sleeping main loop */
} cart_sys_hal_t;

/* =========================================================================
 * 2. Generational Handle Table & Zero-Copy Surface Descriptor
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
    CART_TYPE_BLOB    = 2, /* immutable host buffer reference */
    CART_TYPE_USER    = 0x0100
};

typedef void (*cart_handle_dtor_fn)(void *ptr, void *dtor_ctx);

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

/* =========================================================================
 * 3. Coalescing Event Queue & Generation-Guarded Async Completions
 * ========================================================================= */
typedef enum {
    CART_EV_APP_START  = 1, /* foreground cartridge started (optional launch args) */
    CART_EV_APP_PAUSE  = 2, /* pre-eject notice to persist lightweight state */
    CART_EV_UI         = 3, /* low-frequency semantic UI event (click/page/etc.) */
    CART_EV_ASYNC_DONE = 4, /* background worker completion */
    CART_EV_SERVICE    = 5, /* async service state update (audio/sensor/net) */
    CART_EV_KEY        = 6, /* semantic hardware key (bezel/volume/dpad/power) */
    CART_EV_TIMER      = 7  /* coalesced periodic or one-shot cartridge timer */
} cart_event_type_t;

#define CART_EVENT_INLINE_MAX 64u

typedef struct {
    uint16_t type;
    uint16_t source_svc_id; /* 0 for host system events */
    uint32_t coalesce_key;  /* 0 = strict FIFO; non-zero = replace queued (type,key) */
    uint32_t arg0;          /* node_id / req_id / key_code / timer_id */
    int32_t  arg1;          /* status / value / flags */
    uint16_t payload_len;
    uint8_t  payload[CART_EVENT_INLINE_MAX];
} cart_event_t;

/* Thread-safe: callable from UI task, audio task, or background workers. */
cart_err_t cart_post_event(cart_host_t *host, const cart_event_t *ev);

/* Called by background workers when an async operation finishes.
 * app_gen must match the generation passed into call_async; if the user has
 * already switched cartridges, Host silently drops the stale completion. */
cart_err_t cart_complete_async(cart_host_t *host,
                               uint32_t app_gen,
                               uint32_t req_id,
                               cart_err_t status,
                               const uint8_t *payload,
                               size_t payload_len);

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
     * Worker must later call cart_complete_async(host, app_gen, req_id, ...). */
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
 * 5. Pluggable Cartridge Runner Interface
 *    Phase 0: native_runner (in-process C cartridge compiled against same ABI)
 *    Phase 1: rv32vm_runner (sandboxed RV32IM interpreter executing .cart)
 * ========================================================================= */
typedef enum {
    CART_STEP_WAITING    = 0, /* event handled or guest yielded at wait_event */
    CART_STEP_BUDGET_HIT = 1, /* hit instruction budget; resume on next pump */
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
    cart_err_t (*launch_app)(cart_host_t *host,
                             const char *app_id,
                             const uint8_t *args, size_t args_len);
    void       (*log_msg)(cart_host_t *host, int level, const char *msg, size_t len);
} cart_guest_ops_t;

typedef struct {
    void *ctx;
    cart_err_t (*load)(void *ctx, const uint8_t *image, size_t image_len);
    cart_step_status_t (*step)(void *ctx,
                               cart_host_t *host,
                               const cart_guest_ops_t *ops,
                               const cart_event_t *ev_or_null, /* NULL = resume */
                               uint32_t insn_budget);
    void (*unload)(void *ctx);
} cart_runner_t;

/* Locates cartridge image or static descriptor by app_id (e.g. "launcher"). */
typedef struct {
    void *ctx;
    cart_err_t (*open_app)(void *ctx,
                           const char *app_id,
                           const uint8_t **out_buf,
                           size_t *out_len);
    void       (*close_app)(void *ctx, const uint8_t *buf);
} cart_app_loader_t;

/* =========================================================================
 * 6. Host Lifecycle, Deferred Cartridge Switching & Non-Blocking Pump
 * ========================================================================= */
typedef struct {
    cart_sys_hal_t    sys;
    cart_runner_t     runner;
    cart_app_loader_t loader;
    const char       *fallback_app_id;    /* e.g. "launcher"; loaded on exit/fault */
    uint32_t          fault_timeout_ms;   /* hard cumulative cap per event (e.g. 500) */
    uint32_t          pause_budget_insns; /* bounded budget for CART_EV_APP_PAUSE */
    uint32_t          event_queue_cap;    /* 0 = default (e.g. 64) */
    uint32_t          handle_table_cap;   /* 0 = default (e.g. 256) */
} cart_host_cfg_t;

cart_host_t *cart_host_create(const cart_host_cfg_t *cfg);
void         cart_host_destroy(cart_host_t *host);

/* Requests switching the foreground cartridge. Deferred safely to the start
 * of the next cart_host_pump() so a syscall never destroys its own stack. */
cart_err_t   cart_host_request_switch(cart_host_t *host,
                                      const char *app_id,
                                      const uint8_t *args,
                                      size_t args_len);

typedef struct {
    bool did_work;   /* processed an event, continuation slice, or switch */
    bool needs_more; /* more queued events or unfinished slice pending */
    bool ui_dirty;   /* UI backend marked dirty during this pump cycle */
} cart_pump_result_t;

/* Non-blocking main-loop entry point. Call from LVGL timer, FreeRTOS UI task,
 * or desktop SDL loop. Bounded by both insn_budget and max_time_us. */
cart_pump_result_t cart_host_pump(cart_host_t *host,
                                  uint32_t insn_budget,
                                  uint32_t max_time_us);

#ifdef __cplusplus
}
#endif

#endif /* CARTOS_HOST_H */
