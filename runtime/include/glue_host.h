#ifndef INKOS_GLUE_HOST_H
#define INKOS_GLUE_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * InkOS Glue Host Core (L3) — Minimal Public Interface Skeleton (v0.1 Draft)
 *
 * Design invariants:
 *   1. Host owns the main event loop; VM / App Runner is a passive engine.
 *   2. L2 engines (ibreader, audio, ui_lvgl, weread) register on Host Bus,
 *      never owned by a transient VM instance.
 *   3. Control plane (small events & UI patches) crosses the guest boundary;
 *      data plane (framebuffers / bitmaps) stays in Host PSRAM via handles.
 *   4. App-scoped handles are unconditionally reaped on app switch or fault;
 *      system-scoped services (e.g. background MP3 playback) survive switches.
 *   5. Same ABI runs on Phase 0 native_runner and Phase 1 RV32IM VM runner.
 * ========================================================================= */

typedef struct gh_host gh_host_t;

typedef enum {
    GH_OK            =  0,
    GH_ERR_INVALID   = -1,
    GH_ERR_NOMEM     = -2,
    GH_ERR_NOT_FOUND = -3,
    GH_ERR_BUSY      = -4,
    GH_ERR_DENIED    = -5,
    GH_ERR_OVERFLOW  = -6,
    GH_ERR_IO        = -7,
    GH_ERR_VERSION   = -8,
    GH_ERR_FAULT     = -9
} gh_err_t;

/* =========================================================================
 * 1. Host Core Minimal System HAL
 *    Only primitives needed by the host core itself (memory, monotonic clock,
 *    event-queue synchronization). Display, touch, EPD, audio, and network
 *    drivers are injected directly into their respective L2 modules.
 * ========================================================================= */
typedef struct {
    void *ctx;
    void    *(*alloc_fn)(void *ctx, size_t size);
    void     (*free_fn)(void *ctx, void *ptr);
    uint64_t (*now_us)(void *ctx);
    void     (*lock_fn)(void *ctx);      /* protects cross-thread event queue */
    void     (*unlock_fn)(void *ctx);
    void     (*wake_host_fn)(void *ctx); /* optional: wake sleeping main loop */
} gh_sys_hal_t;

/* =========================================================================
 * 2. Generational Handle Table & Zero-Copy Surface Descriptor
 *    Encoding: upper 16 bits = generation (non-zero), lower 16 bits = slot.
 *    Prevents use-after-free and type confusion across the sandbox boundary.
 * ========================================================================= */
typedef uint32_t gh_handle_t;
#define GH_HANDLE_INVALID ((gh_handle_t)0u)

typedef enum {
    GH_SCOPE_APP    = 0, /* owned by active foreground app; reaped on switch */
    GH_SCOPE_SYSTEM = 1  /* owned by host/service; survives app switches */
} gh_scope_t;

/* Built-in cross-module handle types; domain modules allocate from GH_TYPE_USER */
enum {
    GH_TYPE_NONE    = 0,
    GH_TYPE_SURFACE = 1, /* gh_surface_desc_t: engine -> UI zero-copy frame */
    GH_TYPE_BLOB    = 2, /* immutable host buffer reference */
    GH_TYPE_USER    = 0x0100
};

typedef void (*gh_handle_dtor_fn)(void *ptr, void *dtor_ctx);

gh_handle_t gh_handle_create(gh_host_t *host,
                             uint16_t type_id,
                             gh_scope_t scope,
                             void *ptr,
                             gh_handle_dtor_fn dtor,
                             void *dtor_ctx);

/* Validates both generation and expected_type_id; returns NULL on mismatch. */
void    *gh_handle_get(gh_host_t *host, gh_handle_t h, uint16_t expected_type_id);
gh_err_t gh_handle_release(gh_host_t *host, gh_handle_t h);

/* Zero-copy data plane shared between rendering engines and UI backends.
 * Pixel formats intentionally mirror ibreader native raster outputs (I1/I4/L8). */
typedef enum {
    GH_PIX_I1     = 1, /* 1-bit monochrome (MSB first) */
    GH_PIX_I4     = 2, /* 4-bit 16-level grayscale */
    GH_PIX_L8     = 3, /* 8-bit grayscale */
    GH_PIX_RGB565 = 4  /* optional color/desktop backend */
} gh_pixel_fmt_t;

typedef enum {
    GH_EPD_AUTO         = 0, /* let UI backend & EpdContentPolicy decide */
    GH_EPD_FAST_MONO    = 1, /* fast partial mono update (A2 / DU) */
    GH_EPD_GRAY_QUALITY = 2, /* high-quality grayscale update (GC16 / GL16) */
    GH_EPD_FULL_CLEAR   = 3  /* full flashing refresh to clear ghosting */
} gh_epd_hint_t;

typedef struct {
    uint16_t       width;
    uint16_t       height;
    uint16_t       stride;   /* row stride in bytes */
    gh_pixel_fmt_t fmt;
    gh_epd_hint_t  epd_hint;
    const uint8_t *pixels;   /* stays in Host PSRAM; never copied into VM */
} gh_surface_desc_t;

/* =========================================================================
 * 3. Coalescing Event Queue & Generation-Guarded Async Completions
 * ========================================================================= */
typedef enum {
    GH_EV_APP_START  = 1, /* foreground app initialized (optional launch args) */
    GH_EV_APP_PAUSE  = 2, /* pre-switch notice to persist lightweight state */
    GH_EV_UI         = 3, /* low-frequency semantic UI event (click/page/etc.) */
    GH_EV_ASYNC_DONE = 4, /* background worker completion */
    GH_EV_SERVICE    = 5, /* async service state update (e.g. audio track) */
    GH_EV_KEY        = 6, /* semantic hardware key (bezel/volume/power) */
    GH_EV_TIMER      = 7  /* coalesced periodic or one-shot app timer */
} gh_event_type_t;

#define GH_EVENT_INLINE_MAX 64u

typedef struct {
    uint16_t type;
    uint16_t source_svc_id; /* 0 for host system events */
    uint32_t coalesce_key;  /* 0 = strict FIFO; non-zero = replace queued (type,key) */
    uint32_t arg0;          /* node_id / req_id / key_code / timer_id */
    int32_t  arg1;          /* status / value / flags */
    uint16_t payload_len;
    uint8_t  payload[GH_EVENT_INLINE_MAX];
} gh_event_t;

/* Thread-safe: callable from UI task, audio task, or background workers. */
gh_err_t gh_post_event(gh_host_t *host, const gh_event_t *ev);

/* Called by background workers when an async operation finishes.
 * app_gen must match the generation passed into call_async; if the user has
 * already switched apps, Host silently drops the stale completion. */
gh_err_t gh_complete_async(gh_host_t *host,
                           uint32_t app_gen,
                           uint32_t req_id,
                           gh_err_t status,
                           const uint8_t *payload,
                           size_t payload_len);

/* =========================================================================
 * 4. L2 Service Registration Contract (Host Capability Bus)
 *    Static registration on ESP32; optional dlopen(gh_module_init_fn) on POSIX.
 * ========================================================================= */
typedef struct {
    const char *name;     /* e.g. "ui.tree", "reader", "audio", "weread" */
    uint16_t    version;  /* major protocol version checked by svc_bind */
    void       *ctx;

    /* Fast non-blocking call (microseconds to low milliseconds). */
    gh_err_t (*call_sync)(void *ctx,
                          gh_host_t *host,
                          uint16_t op,
                          const uint8_t *req, size_t req_len,
                          uint8_t *resp, size_t *resp_io_len);

    /* Non-blocking async dispatch: enqueue to worker and return immediately.
     * Worker must later call gh_complete_async(host, app_gen, req_id, ...). */
    gh_err_t (*call_async)(void *ctx,
                           gh_host_t *host,
                           uint32_t app_gen,
                           uint32_t req_id,
                           uint16_t op,
                           const uint8_t *req, size_t req_len);

    /* Optional: called before foreground app teardown (clear UI root, cancel
     * in-flight preload jobs belonging to old_app_gen, etc.). */
    void (*on_app_unload)(void *ctx, gh_host_t *host, uint32_t old_app_gen);
} gh_service_t;

gh_err_t gh_register_service(gh_host_t *host,
                             const gh_service_t *svc,
                             uint16_t *out_svc_id);

gh_err_t gh_bind_service(gh_host_t *host,
                         const char *name,
                         uint16_t min_ver,
                         uint16_t *out_svc_id);

/* Signal to Host that the UI backend has pending visual changes to flush. */
void     gh_host_mark_ui_dirty(gh_host_t *host);
uint32_t gh_host_app_gen(const gh_host_t *host);

/* Optional POSIX dynamic module entry symbol ("inkos_module_init"). */
typedef gh_err_t (*gh_module_init_fn)(gh_host_t *host);

/* =========================================================================
 * 5. Pluggable Guest Runner Interface
 *    Phase 0: native_runner (in-process C app compiled against same ABI)
 *    Phase 1: rv32vm_runner (sandboxed RV32IM interpreter executing .bin)
 * ========================================================================= */
typedef enum {
    GH_STEP_WAITING    = 0, /* event handled or guest yielded at wait_event */
    GH_STEP_BUDGET_HIT = 1, /* hit instruction budget; resume on next pump */
    GH_STEP_EXITED     = 2, /* guest exited normally -> return to fallback */
    GH_STEP_FAULT      = 3  /* OOB / illegal opcode / watchdog -> kill & recover */
} gh_step_status_t;

/* Fixed host primitives exposed to guests (VM ecalls map directly here). */
typedef struct {
    gh_err_t (*svc_bind)(gh_host_t *host,
                         const char *name, uint16_t min_ver,
                         uint16_t *out_id);
    gh_err_t (*svc_call)(gh_host_t *host,
                         uint16_t svc_id, uint16_t op,
                         const uint8_t *req, size_t req_len,
                         uint8_t *resp, size_t *resp_io_len);
    gh_err_t (*svc_start)(gh_host_t *host,
                          uint16_t svc_id, uint16_t op,
                          const uint8_t *req, size_t req_len,
                          uint32_t *out_req_id);
    gh_err_t (*handle_drop)(gh_host_t *host, gh_handle_t h);
    gh_err_t (*launch_app)(gh_host_t *host,
                           const char *app_id,
                           const uint8_t *args, size_t args_len);
    void     (*log_msg)(gh_host_t *host, int level, const char *msg, size_t len);
} gh_guest_ops_t;

typedef struct {
    void *ctx;
    gh_err_t (*load)(void *ctx, const uint8_t *image, size_t image_len);
    gh_step_status_t (*step)(void *ctx,
                             gh_host_t *host,
                             const gh_guest_ops_t *ops,
                             const gh_event_t *ev_or_null, /* NULL = resume slice */
                             uint32_t insn_budget);
    void (*unload)(void *ctx);
} gh_runner_t;

/* Locates app bytecode or static descriptor by app_id (e.g. "launcher", "weread"). */
typedef struct {
    void *ctx;
    gh_err_t (*open_app)(void *ctx,
                         const char *app_id,
                         const uint8_t **out_buf,
                         size_t *out_len);
    void     (*close_app)(void *ctx, const uint8_t *buf);
} gh_app_loader_t;

/* =========================================================================
 * 6. Host Lifecycle, Deferred App Switching & Non-Blocking Pump
 * ========================================================================= */
typedef struct {
    gh_sys_hal_t    sys;
    gh_runner_t     runner;
    gh_app_loader_t loader;
    const char     *fallback_app_id;   /* e.g. "launcher"; loaded on exit/fault */
    uint32_t        fault_timeout_ms;  /* hard cumulative cap per event (e.g. 500) */
    uint32_t        pause_budget_insns;/* bounded budget for GH_EV_APP_PAUSE */
    uint32_t        event_queue_cap;   /* 0 = default (e.g. 64) */
    uint32_t        handle_table_cap;  /* 0 = default (e.g. 256) */
} gh_host_cfg_t;

gh_host_t *gh_host_create(const gh_host_cfg_t *cfg);
void       gh_host_destroy(gh_host_t *host);

/* Requests switching the foreground app. Deferred safely to the start of the
 * next gh_host_pump() call so a guest syscall never destroys its own stack. */
gh_err_t   gh_host_request_switch(gh_host_t *host,
                                  const char *app_id,
                                  const uint8_t *args,
                                  size_t args_len);

typedef struct {
    bool did_work;   /* processed an event, continuation slice, or app switch */
    bool needs_more; /* more queued events or unfinished slice pending */
    bool ui_dirty;   /* UI backend marked dirty during this pump cycle */
} gh_pump_result_t;

/* Non-blocking main-loop entry point. Call from LVGL timer, FreeRTOS UI task,
 * or desktop SDL loop. Bounded by both insn_budget and max_time_us. */
gh_pump_result_t gh_host_pump(gh_host_t *host,
                              uint32_t insn_budget,
                              uint32_t max_time_us);

#ifdef __cplusplus
}
#endif

#endif /* INKOS_GLUE_HOST_H */
