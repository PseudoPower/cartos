#ifndef CARTOS_HOST_H
#define CARTOS_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * CartOS Core (L3) — Minimal Public Host Interface (v0.5 Draft)
 *
 * Cartridge-style microkernel host runtime for ESP32, embedded Linux, and
 * macOS/Linux native hosts. Pure C11; completely display- and domain-agnostic.
 *
 * Design invariants:
 *   1. Host owns the main event loop; the cartridge runner (VM / native) is
 *      a passive embeddable engine driven via bounded non-blocking steps
 *      with both instruction budget and monotonic wall-clock deadline.
 *   2. Native engines (UI, reader, audio, crypto, archive, protocols) register
 *      on the Host Capability Bus, never owned by a transient VM instance.
 *   3. Control plane (small events & UI patches) crosses the guest boundary;
 *      data plane (surfaces / blobs / streams) stays in Host RAM/PSRAM.
 *   4. Async workers NEVER create CART_SCOPE_APP handles directly; they
 *      transfer resource ownership into cart_complete_async() so Host binds
 *      the handle atomically under matching app_gen or frees it exactly once.
 *   5. Non-blocking PREFLIGHT runs on a pinned load_id BEFORE pausing or
 *      unloading the active foreground cartridge. Incompatible targets never
 *      disrupt the running app.
 *   6. Cartridge startup (CART_EV_APP_START), pause (CART_EV_APP_PAUSE), and
 *      async launch failure (CART_EV_LAUNCH_FAILED) are managed by Host state
 *      slots rather than competing with the finite FIFO event queue.
 *   7. Accepted svc_start requests pre-reserve a dedicated async completion
 *      slot (separate from the general FIFO queue), guaranteeing exactly one
 *      terminal delivery within the same app_gen even if the FIFO is full.
 *   8. A service owns the allocation. Its originating account pays from
 *      reservation through final release, including after an app switch.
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
    CART_ERR_FAULT     = -10,
    CART_ERR_QUOTA     = -11  /* policy limit, distinct from allocator failure */
} cart_err_t;

/* =========================================================================
 * 1. Host Core Minimal System HAL
 *    Only primitives required by CartOS Core itself (memory, monotonic clock,
 *    synchronization). Board peripherals (EPD/OLED/LCD, touch, audio, storage,
 *    network) are injected directly into their respective L2 modules.
 * ========================================================================= */
typedef struct {
    void *ctx;
    void    *(*alloc_fn)(void *ctx, size_t size);
    void     (*free_fn)(void *ctx, void *ptr);
    uint64_t (*now_us)(void *ctx);       /* strictly monotonic clock in microseconds */
    void     (*lock_fn)(void *ctx);      /* protects queues, async slots, handle release and memory ledger */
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

/* Main thread only. get validates generation/type and returns a borrowed
 * pointer (NULL on mismatch). release/eject invalidates the ID immediately
 * and runs its dtor once outside the lock. For shared objects that dtor
 * drops the handle's reference only. Pin inputs before dispatching work.
 * release is host-side and accepts both scopes. It takes the HAL lock to
 * validate and detach, so never call it with that lock held. Guests go
 * through cart_guest_ops_t.handle_drop, which is limited to APP handles. */
void      *cart_handle_get(cart_host_t *host,
                           cart_handle_t h,
                           uint16_t expected_type_id);
cart_err_t cart_handle_release(cart_host_t *host, cart_handle_t h);

/* Zero-copy data plane shared between any rendering engine and UI backend. */
typedef enum {
    CART_PIX_I1       = 1, /* MSB first, 0 black, 1 white */
    CART_PIX_I4       = 2, /* even x in high nibble, 0 black .. 15 white */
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

/* Immutable raw rows, no palette prefix. pixels points to row 0, with
 * stride >= ceil(width * bpp / 8) and pixel_bytes >= stride * height.
 * Require positive dimensions, ignore unused bits and padding on every row.
 * A consumer that keeps the descriptor after handle_drop/eject must retain
 * before binding and release after the last read (including async display).
 * These thread-safe callbacks pin BOTH descriptor and pixels. Both NULL
 * only for immutable static storage. Never pass raw I1/I4 to a decoder
 * expecting an indexed palette at byte zero. */
typedef struct cart_surface_desc cart_surface_desc_t;
struct cart_surface_desc {
    uint16_t            width;
    uint16_t            height;
    uint16_t            stride; /* bytes */
    cart_pixel_fmt_t    fmt;
    cart_refresh_hint_t refresh_hint;
    const uint8_t      *pixels;
    size_t              pixel_bytes;
    void (*retain)(const cart_surface_desc_t *surface);
    void (*release)(const cart_surface_desc_t *surface);
};

/* Validate once when accepting a Surface, before retaining or drawing it. */
static inline bool cart_surface_valid(const cart_surface_desc_t *s)
{
    if (!s || !s->pixels || !s->width || !s->height ||
        ((s->retain == NULL) != (s->release == NULL))) return false;

    size_t row_bytes;
    switch (s->fmt) {
    case CART_PIX_I1:       row_bytes = ((size_t)s->width + 7u) / 8u; break;
    case CART_PIX_I4:       row_bytes = ((size_t)s->width + 1u) / 2u; break;
    case CART_PIX_L8:       row_bytes = s->width; break;
    case CART_PIX_RGB565:   row_bytes = (size_t)s->width * 2u; break;
    case CART_PIX_RGBA8888: row_bytes = (size_t)s->width * 4u; break;
    default: return false;
    }
    return s->stride >= row_bytes && s->pixel_bytes >= (size_t)s->stride * s->height;
}

/* Read-only host buffer exposed to cartridges via CART_TYPE_BLOB + blob_read(). */
typedef struct {
    const uint8_t *data;
    uint32_t       len;
} cart_blob_desc_t;

/* =========================================================================
 * 3. Manifest, Preflight Diagnostics & Authorization Policy
 *    Core stays format-agnostic (no JSON/file parsing): loaders populate
 *    cart_manifest_t and Core runs one unified check for scan, preflight,
 *    and CLI diagnostics.
 * ========================================================================= */
#define CART_APP_ID_MAX       32u /* including NUL terminator */
#define CART_SVC_NAME_MAX     24u /* including NUL terminator */
#define CART_MANIFEST_MAX_REQ 16u
#define CART_MANIFEST_MAX_OPT 16u
#define CART_EVENT_INLINE_MAX 64u
#define CART_LAUNCH_ARGS_MAX  CART_EVENT_INLINE_MAX

typedef enum {
    CART_ARCH_NATIVE = 1, /* Phase 0 in-process C cartridge */
    CART_ARCH_RV32IM = 2  /* Phase 1 RV32IM sandboxed .cart bytecode */
} cart_arch_t;

typedef struct {
    char     name[CART_SVC_NAME_MAX];
    uint16_t major_ver; /* exact major version required (no implicit >= matching) */
} cart_svc_dep_t;

/* Values in bytes. Omitted fields are zero. A zero preference requests
 * the profile ceiling. A nonzero preference must cover the minimum. */
typedef struct {
    uint32_t host_memory_min_bytes;
    uint32_t host_memory_preferred_bytes;
} cart_resource_req_t;

/* 888 B on ILP32 and LP64. Reuse one host-owned inspect buffer, never
 * allocate this on the pump stack. XIP/native requires image_bytes == 0,
 * a copied image requires image_bytes > 0. */
typedef struct {
    char           id[CART_APP_ID_MAX];
    uint16_t       abi_ver;     /* required CartOS guest ABI version (e.g. 1) */
    uint16_t       arch;        /* cart_arch_t */
    uint32_t       ram_bytes;   /* writable data + bss + stack + heap budget */
    uint32_t       image_bytes; /* code + rodata RAM size if non-XIP (0 if XIP/native) */
    uint8_t        req_count;   /* <= CART_MANIFEST_MAX_REQ */
    uint8_t        opt_count;   /* <= CART_MANIFEST_MAX_OPT */
    cart_svc_dep_t requires_svc[CART_MANIFEST_MAX_REQ];
    cart_svc_dep_t optional_svc[CART_MANIFEST_MAX_OPT];
    cart_resource_req_t resources; /* host allocations only, excludes RAM/image */
} cart_manifest_t;

typedef enum {
    CART_PF_OK               = 0,
    CART_PF_LOAD_ERROR       = 1, /* missing image, IO error, corrupt manifest */
    CART_PF_MANIFEST_INVALID = 2, /* bad fields, id mismatch, req/opt overlap */
    CART_PF_ABI_MISMATCH     = 3,
    CART_PF_ARCH_MISMATCH    = 4,
    CART_PF_RAM_EXCEEDED     = 5,
    CART_PF_IMAGE_EXCEEDED   = 6,
    CART_PF_SVC_MISSING      = 7,
    CART_PF_SVC_VER_MISMATCH = 8,
    CART_PF_SVC_DENIED       = 9, /* blocked by authorize_svc policy */
    CART_PF_HOST_MEMORY_EXCEEDED = 10 /* expected minimum vs profile ceiling */
} cart_preflight_reason_t;

typedef struct {
    char                    app_id[CART_APP_ID_MAX];
    cart_preflight_reason_t reason;
    char                    detail_name[CART_SVC_NAME_MAX]; /* failing service name if any */
    uint32_t                expected; /* required ABI / arch / major_ver / bytes */
    uint32_t                actual;   /* host supported ABI / arch / ver / limit */
    cart_err_t              io_err;   /* underlying error when reason == CART_PF_LOAD_ERROR */
} cart_preflight_diag_t;

/* Exact 64-byte payload carried inside CART_EV_LAUNCH_FAILED.payload[]
 * (ev.arg0 = cart_preflight_reason_t, ev.arg1 = io_err). Zero implicit padding. */
typedef struct {
    uint32_t expected;
    uint32_t actual;
    char     app_id[CART_APP_ID_MAX];
    char     detail_name[CART_SVC_NAME_MAX];
} cart_launch_fail_payload_t;

/* Synchronous, borrowed diagnostic. Copy it to keep it. No host mutation
 * or reentry. optional is true only for a failed optional dependency. */
typedef void (*cart_preflight_visit_fn)(void *ctx,
                                        const cart_preflight_diag_t *diag,
                                        bool optional);

/* Optional per-app service authorization policy shared by PREFLIGHT and svc_bind().
 * Manifest declarations NEVER grant privilege; returning false denies binding.
 * NULL allows access to all registered services. */
typedef bool (*cart_authorize_svc_fn)(void *ctx,
                                      const char *app_id,
                                      const char *svc_name,
                                      uint16_t major_ver);

/* =========================================================================
 * 4. Coalescing Event Queue & Ownership-Safe Async Completions
 * ========================================================================= */
typedef enum {
    CART_EV_APP_START     = 1, /* arg0 = effective host memory grant in bytes, payload = args */
    CART_EV_APP_PAUSE     = 2, /* synthesized pre-eject notice under pause budget */
    CART_EV_UI            = 3, /* low-frequency semantic UI event (click/page/etc.) */
    CART_EV_ASYNC_DONE    = 4, /* published from pre-reserved async completion slot */
    CART_EV_SERVICE       = 5, /* async service state update (audio/sensor/net) */
    CART_EV_KEY           = 6, /* semantic hardware key (bezel/volume/dpad/power) */
    CART_EV_TIMER         = 7, /* coalesced periodic or one-shot cartridge timer */
    CART_EV_LAUNCH_FAILED = 8  /* synthesized to caller when async preflight fails */
} cart_event_type_t;

/* Special target_app_gen value: event survives cartridge switches and is
 * delivered to the active cartridge only AFTER CART_EV_APP_START completes. */
#define CART_APP_GEN_SYSTEM ((uint32_t)0u)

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
    uint32_t      arg0;           /* START grant / node_id / req_id / key_code / timer_id / pf_reason */
    int32_t       arg1;           /* status (cart_err_t) / value / flags / io_err */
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
    void               *dtor_ctx; /* owning object/context retains any memory ticket */
} cart_async_resource_t;

/* Thread-safe: callable from UI task, audio task, or background workers.
 * - Accepts only the ordinary types UI, SERVICE, KEY and TIMER. Any other value,
 *   host-synthesized (APP_START, APP_PAUSE, ASYNC_DONE, LAUNCH_FAILED) or undefined,
 *   returns CART_ERR_INVALID before any other check, without queueing or waking Host.
 *   Async results go through cart_complete_async().
 * - Rejects payload_len > CART_EVENT_INLINE_MAX with CART_ERR_OVERFLOW.
 * - If ev->target_app_gen != CART_APP_GEN_SYSTEM and no matching live app_gen,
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
 * 4a. Host-only memory accounting. No guest pointers, tickets or new ecalls.
 *     All policy limits are bytes. Zero capacity means no charges allowed.
 * ========================================================================= */
typedef struct {
    uint32_t max_app_host_bytes;    /* one foreground generation */
    uint32_t app_pool_bytes;        /* all live and draining generations */
    uint32_t system_pool_bytes;     /* shared caches, not app-private work */
    uint32_t background_pool_bytes; /* independent persistent work, e.g. audio */
} cart_mem_profile_t;

typedef struct {
    uint32_t max_app_bytes; /* per (app_gen, svc_id), UINT32_MAX for no extra cap */
    bool allow_system;      /* host-authorized shared work only */
    bool allow_background;  /* host-authorized background work only */
} cart_mem_policy_t;

typedef enum {
    CART_MEM_APP = 0, CART_MEM_SYSTEM = 1, CART_MEM_BACKGROUND = 2
} cart_mem_pool_t;

typedef struct {
    uint32_t app_gen; /* nonzero for APP, zero for SYSTEM/BACKGROUND */
    uint16_t svc_id;  /* trusted registration ID, not supplied by Guest */
    cart_mem_pool_t pool;
} cart_mem_account_t;

typedef struct {
    uint32_t reserved_bytes;  /* pending physical allocation */
    uint32_t committed_bytes; /* includes pinned and cached allocations */
    uint32_t peak_bytes;      /* high water of reserved + committed */
} cart_mem_usage_t;

typedef struct {
    uint32_t app_gen;     /* zero if idle */
    uint32_t grant_bytes; /* fixed until retirement */
    cart_mem_usage_t active;
    cart_mem_usage_t app_pool; /* includes active, do not sum these two */
    cart_mem_usage_t system;
    cart_mem_usage_t background;
} cart_mem_stats_t;

typedef struct cart_mem_ledger cart_mem_ledger_t;
typedef uint64_t cart_mem_ticket_t; /* opaque, unique within one host, zero invalid */

/* Borrowed through final producer join and teardown. */
cart_mem_ledger_t *cart_host_memory(cart_host_t *host);

/* Thread-safe, take the HAL lock internally. Never call under the host lock.
 * Reserve the upper bound BEFORE allocating or enqueueing. One ticket per
 * allocation or arena. Out ticket is written only on success. QUOTA means
 * a hard limit, BUSY means no free ticket, STALE means retired generation.
 * Commit once with 0 < actual <= reserved, returning any unused allowance.
 * Release once after freeing storage or to cancel an uncommitted reservation.
 * Retirement blocks new charges but permits settling existing tickets.
 * Shared references carry the original ticket until the final reader exits. */
cart_err_t cart_mem_reserve(cart_mem_ledger_t *ledger, cart_mem_account_t account,
                            size_t bytes, cart_mem_ticket_t *out_ticket);
cart_err_t cart_mem_commit(cart_mem_ledger_t *ledger, cart_mem_ticket_t ticket,
                           size_t actual_bytes);
cart_err_t cart_mem_release(cart_mem_ledger_t *ledger, cart_mem_ticket_t ticket);
cart_err_t cart_mem_snapshot(cart_mem_ledger_t *ledger, cart_mem_stats_t *out);

/* =========================================================================
 * 5. L2 Service Registration Contract (Host Capability Bus)
 *    Static registration on MCU; optional dlopen(cart_module_init_fn) on POSIX.
 *    Multiple major versions of the same service name may coexist (e.g. a v1
 *    compatibility shim alongside v2); duplicate (name, version) is rejected.
 * ========================================================================= */
typedef struct {
    const char *name;     /* e.g. "ui.tree", "reader", "audio", "crypto" */
    uint16_t    version;  /* exact major version served by this registration */
    void       *ctx;

    cart_mem_policy_t memory; /* set at registration by the product profile */

    /* Host supplies the APP account by value for both entry points.
     * Propagate the origin through delegated work. Never use current app_gen
     * to bill a worker. Keep synchronous callbacks fast and non-blocking. */
    cart_err_t (*call_sync)(void *ctx,
                            cart_host_t *host,
                            cart_mem_account_t account,
                            uint16_t op,
                            const uint8_t *req, size_t req_len,
                            uint8_t *resp, size_t *resp_io_len);

    /* Host has already reserved a completion slot for (account.app_gen, req_id).
     * Enqueue without blocking. Copy account by value into the job.
     * Reserve job inputs, scratch and result budget before acceptance.
     * req is borrowed ONLY during this call. Before enqueue, copy/decode it
     * and retain every input on the main thread or take immutable snapshots.
     * Workers never borrow guest memory or look up handles. Drop job refs
     * after last use, including cancellation. On synchronous failure undo
     * all tickets/copies/pins, never complete, and Host returns the reserved slot. */
    cart_err_t (*call_async)(void *ctx,
                             cart_host_t *host,
                             cart_mem_account_t account,
                             uint32_t req_id,
                             uint16_t op,
                             const uint8_t *req, size_t req_len);

    /* Detach UI, cancel queued jobs and signal running jobs without waiting.
     * Running jobs keep their own input refs through last use. A late result
     * is consumed by cart_complete_async even after shutdown, before join. */
    void (*on_app_unload)(void *ctx, cart_host_t *host, uint32_t old_app_gen);
} cart_service_t;

/* Freeze registrations before starting workers. Host borrows svc, its name
 * and ctx through destroy. IDs start at 1. */
cart_err_t cart_register_service(cart_host_t *host,
                                 const cart_service_t *svc,
                                 uint16_t *out_svc_id);

/* Binds exact major_ver for the active cartridge (host if no active app).
 * Distinguishes CART_ERR_NOT_FOUND (no service of that name), CART_ERR_VERSION
 * (name exists but not at major_ver), and CART_ERR_DENIED (policy rejected). */
cart_err_t cart_bind_service(cart_host_t *host,
                             const char *name,
                             uint16_t major_ver,
                             uint16_t *out_svc_id);

/* Read-only scan/launch/CLI check. expected_app_id is the requested/catalog
 * ID, independent of the manifest. ID mismatch or malformed input stops
 * traversal with MANIFEST_INVALID. Otherwise visit ALL issues in order:
 * ABI, arch, RAM, image, host memory, requires[], optional[] in order.
 * Optional out_grant_bytes reports the static grant on success, zero on
 * failure. The ceiling is min(max_app_host_bytes, app_pool_bytes). Below
 * minimum return CART_ERR_QUOTA. Otherwise clamp the requested preference
 * to the ceiling. No reservation or heap sample. At activation clamp again
 * to residual APP pool capacity. Below minimum then fails with CART_ERR_BUSY.
 * Service checks use the target identity and the same rules as svc_bind.
 * Zero all unused diagnostic fields and string tails. visit may be NULL.
 * out_first receives the first blocker or CART_PF_OK, always keyed by
 * expected_app_id. Only blockers fail the call. No writes
 * to the host's launch diagnostic or failure slot. */
cart_err_t cart_host_check_manifest(const cart_host_t *host,
                                    const char *expected_app_id,
                                    const cart_manifest_t *manifest,
                                    bool is_xip,
                                    cart_preflight_diag_t *out_first,
                                    cart_preflight_visit_fn visit,
                                    void *visit_ctx,
                                    uint32_t *out_grant_bytes);

/* Signal to Host that the UI backend has pending visual changes to flush. */
void     cart_host_mark_ui_dirty(cart_host_t *host);
uint32_t cart_host_app_gen(const cart_host_t *host);

/* Optional POSIX dynamic module entry symbol ("cartos_module_init"). */
typedef cart_err_t (*cart_module_init_fn)(cart_host_t *host);

/* =========================================================================
 * 6. Pluggable Cartridge Runner & Two-Stage Non-Blocking Loader
 *    Phase 0: native_runner (in-process C) + mock_runner (interruptible tests)
 *    Phase 1: rv32vm_runner (sandboxed RV32IM interpreter executing .cart)
 * ========================================================================= */
typedef enum {
    CART_STEP_WAITING    = 0, /* event handled or guest yielded at wait_event */
    CART_STEP_BUDGET_HIT = 1, /* hit insn_budget or deadline_us; resume next pump */
    CART_STEP_EXITED     = 2, /* cartridge exited normally */
    CART_STEP_FAULT      = 3  /* OOB / illegal opcode / watchdog -> kill & recover */
} cart_step_status_t;

/* Fixed host primitives exposed to cartridges (VM ecalls map directly here). */
typedef struct {
    cart_err_t (*svc_bind)(cart_host_t *host,
                           const char *name, uint16_t major_ver,
                           uint16_t *out_id);
    cart_err_t (*svc_call)(cart_host_t *host,
                           uint16_t svc_id, uint16_t op,
                           const uint8_t *req, size_t req_len,
                           uint8_t *resp, size_t *resp_io_len);
    cart_err_t (*svc_start)(cart_host_t *host,
                            uint16_t svc_id, uint16_t op,
                            const uint8_t *req, size_t req_len,
                            uint32_t *out_req_id);
    /* Releases APP-scope handles only. A live SYSTEM handle returns
     * CART_ERR_DENIED and stays valid, its dtor does not run. Stale or unknown
     * IDs return CART_ERR_NOT_FOUND, CART_HANDLE_INVALID returns CART_ERR_INVALID.
     * Scope check and detach share one HAL lock section. */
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
    /* Launcher mode: accepts candidate switch for async PREFLIGHT (CART_OK);
     * preflight failure notifies caller via CART_EV_LAUNCH_FAILED.
     * Single-app mode: always returns CART_ERR_DENIED. */
    cart_err_t (*launch_app)(cart_host_t *host,
                             const char *app_id,
                             const uint8_t *args, size_t args_len);
    void       (*log_msg)(cart_host_t *host, int level, const char *msg, size_t len);
} cart_guest_ops_t;

typedef struct {
    void *ctx;
    /* Borrows image until unload on success. Failure leaves no live state. */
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
    CART_LOAD_PENDING = 0, /* still reading/verifying off the main loop */
    CART_LOAD_READY   = 1, /* requested stage (inspect or body) completed */
    CART_LOAD_ERROR   = 2  /* missing / IO error / bad CRC / image changed */
} cart_load_status_t;

/* Two-stage non-blocking loader sharing a single pinned load_id:
 *   Stage 1 (PREFLIGHT): begin_inspect -> poll_inspect -> manifest & is_xip
 *     Pins open file or version fingerprint while old cartridge stays running.
 *   Stage 2 (LOADING):   begin_load_body -> poll_load_body -> image buffer
 *     Called only after preflight passes and old cartridge is unloaded; verifies
 *     the loaded body still matches Stage 1 (no Manifest-vs-Body TOCTOU).
 *   Cleanup:             release_load(load_id, buf_or_null)
 *     Nonzero IDs. Only successful begin_inspect creates an obligation.
 *     Move once: candidate -> pending -> loading -> active.
 *     Release exactly once on rejection, cancellation, load failure or after unload.
 *     Before PAUSE, foreground exit/fault discards even a passed pending
 *     target (NULL buffer, no body). Shutdown cancels at any stage.
 *     poll_load_body lends the buffer ONLY on READY. Pass that exact pointer
 *     to release_load even on runner.load failure, otherwise pass NULL.
 *     Nonblocking cancellation detaches late results. Loader owns unfinished
 *     I/O and must not retain poll output pointers or reuse live IDs. */
typedef struct {
    void *ctx;
    cart_err_t (*begin_inspect)(void *ctx, const char *app_id, uint32_t load_id);
    cart_load_status_t (*poll_inspect)(void *ctx,
                                       uint32_t load_id,
                                       cart_manifest_t *out_manifest,
                                       bool *out_is_xip,
                                       cart_err_t *out_err);
    cart_err_t (*begin_load_body)(void *ctx, uint32_t load_id);
    cart_load_status_t (*poll_load_body)(void *ctx,
                                         uint32_t load_id,
                                         const uint8_t **out_buf,
                                         size_t *out_len,
                                         cart_err_t *out_err);
    void (*release_load)(void *ctx, uint32_t load_id, const uint8_t *buf);
} cart_app_loader_t;

/* =========================================================================
 * 7. Host Mode, Lifecycle, Safe Shutdown & Non-Blocking Pump
 * ========================================================================= */
typedef enum {
    CART_HOST_MODE_LAUNCHER   = 0, /* multi-app device: exit -> home, fault -> fallback */
    CART_HOST_MODE_SINGLE_APP = 1  /* standalone process: deny switch, exit/fault -> stop */
} cart_host_mode_t;

typedef enum {
    CART_STOP_NONE             = 0, /* host still active */
    CART_STOP_APP_EXITED       = 1, /* single-app exited cleanly (exit code 0) */
    CART_STOP_PREFLIGHT_FAILED = 2, /* single-app failed manifest/dependency preflight */
    CART_STOP_LOAD_FAILED      = 3, /* single-app image load/CRC/runner.load failed */
    CART_STOP_APP_FAULT        = 4, /* single-app faulted or exceeded event timeout */
    CART_STOP_FALLBACK_FAILED  = 5, /* launcher mode: built-in fallback failed/faulted */
    CART_STOP_SHUTDOWN         = 6  /* cart_host_shutdown() was requested */
} cart_stop_reason_t;

typedef struct {
    cart_sys_hal_t        sys;
    cart_runner_t         runner;
    cart_app_loader_t     loader;
    cart_host_mode_t      mode;
    const char           *home_app_id;          /* launcher mode: normal exit target (defaults to fallback) */
    const char           *fallback_app_id;      /* launcher mode: safe Flash-XIP recovery target */
    cart_authorize_svc_fn authorize_svc;        /* optional policy callback; NULL allows all */
    void                 *authorize_ctx;
    uint16_t              supported_abi_ver;    /* required, nonzero, e.g. 1 */
    uint16_t              runner_arch;          /* required, CART_ARCH_NATIVE or CART_ARCH_RV32IM */
    uint32_t              max_app_ram_bytes;    /* 0 = unlimited */
    uint32_t              max_app_image_bytes;  /* 0 = unlimited, including copied images */
    cart_mem_profile_t    memory;               /* separate from RAM and image */
    uint32_t              event_wall_timeout_ms;/* dispatch through last return (0 disables, e.g. 300) */
    uint32_t              event_exec_timeout_ms;/* optional cumulative exec cap (0 = disabled, e.g. 100) */
    uint32_t              pause_budget_insns;   /* total PAUSE gas (0 skips PAUSE, e.g. 20000) */
    uint32_t              pause_wall_timeout_ms;/* PAUSE wall from its first step (0 disables, e.g. 30) */
    uint32_t              event_queue_cap;      /* 0 = default (64); rejected if cap * slot exceeds SIZE_MAX */
    uint32_t              async_table_cap;      /* 0 = default (16); pre-reserved async slots */
    uint32_t              handle_table_cap;     /* 0 = default (256) */
} cart_host_cfg_t;

/* Returns NULL if cfg is incomplete, a table capacity cannot be represented,
 * supported_abi_ver is 0, or runner_arch is not CART_ARCH_NATIVE or CART_ARCH_RV32IM. */
cart_host_t *cart_host_create(const cart_host_cfg_t *cfg);

/* Main thread, between pumps. Shutdown rejects new work, retires app_gen,
 * cancels candidate/pending/loading, detaches jobs, reaps APP slots/handles,
 * unloads and releases the active image. No new launch, no blocking join.
 * Product then stops and joins ALL producers (including loader, UI/display
 * and L2 workers), drains outstanding reads and only then calls destroy to
 * reap SYSTEM handles. Flush module pools and release backing tickets
 * before freeing the ledger. Keep module contexts alive throughout.
 * After SYSTEM dtors, destroy frees host memory only if all three pools hold
 * zero reserved and committed bytes, and returns CART_OK. Otherwise it frees
 * nothing, the host stays valid for settling the remaining tickets and calling
 * destroy again, and it returns CART_ERR_BUSY. A NULL host returns
 * CART_ERR_INVALID. */
void         cart_host_shutdown(cart_host_t *host);
cart_err_t   cart_host_destroy(cart_host_t *host);

/* Requests starting/switching to app_id.
 * - Synchronously validates and deep-copies app_id (< CART_APP_ID_MAX) and
 *   args (<= CART_LAUNCH_ARGS_MAX) BEFORE returning; caller may overwrite/free
 *   its buffers immediately.
 * - Returns CART_ERR_OVERFLOW if app_id or args exceeds limits without altering state.
 * - CART_ERR_BUSY during inspect, pending switch, PAUSE, body load, or
 *   until a pending launch failure is dispatched to its original app_gen.
 *   Copy the failure into the event before freeing the notification slot.
 * - In CART_HOST_MODE_SINGLE_APP, allowed once for initial launch; subsequent
 *   switches return CART_ERR_DENIED.
 * - A synchronous begin_inspect failure is returned to the caller and stays
 *   retryable. It does not start fallback. Cold start uses cart_host_start. */
cart_err_t   cart_host_request_switch(cart_host_t *host,
                                      const char *app_id,
                                      const uint8_t *args,
                                      size_t args_len);

/* Cold-start entry. Owns an unaccepted first request: if begin_inspect fails
 * synchronously, launcher mode tries fallback_app_id once and single-app mode
 * stops with CART_STOP_PREFLIGHT_FAILED. Returns the first request's error
 * even when launcher fallback was accepted; pump afterwards unless
 * stop_reason is already set. Later cart_host_request_switch failures stay
 * retryable. A load_id that begin_inspect never created is never released.
 * Valid only while the host is idle with no foreground and no in-flight load. */
cart_err_t   cart_host_start(cart_host_t *host,
                             const char *app_id,
                             const uint8_t *args,
                             size_t args_len);

/* Most recent launch check only, valid until the next launch check. */
const cart_preflight_diag_t *cart_host_last_preflight_diag(const cart_host_t *host);

typedef struct {
    bool               did_work;     /* executed a lifecycle step, event, or continuation slice */
    bool               needs_more;   /* Host has immediately runnable work (preflight ready,
                                      * pending switch, START/PAUSE, BUDGET_HIT slice,
                                      * ready async slot, pending launch-fail, or queued event) */
    bool               waiting_load; /* waiting on async inspect/body IO with no runnable work */
    bool               ui_dirty;     /* UI backend marked dirty during this pump cycle */
    cart_stop_reason_t stop_reason;  /* CART_STOP_NONE while running; tells host why to stop/recover */
} cart_pump_result_t;

/* Main thread. Check event wall and cumulative step time before each step
 * and after EVERY return (including WAITING/EXITED). At >= cap, fault or
 * finish PAUSE. Pass the earliest nonzero absolute deadline among pump,
 * event and remaining execution time. PAUSE replaces both event limits
 * with its own wall cap and total instruction budget. The PAUSE wall
 * starts at its first step, not when the switch is accepted. Resumed
 * slices keep that deadline.
 * max_time_us == 0 disables only the pump clock. An event leaves its queue
 * or slot only once the pump deadline allows its first step. Otherwise it
 * stays pending with needs_more set. On PAUSE BUDGET_HIT
 * charge the entire instruction grant against remaining PAUSE gas.
 * Finish a sliced event first. Lifecycle beats regular dispatch. Alternate
 * FIFO and READY when both have work, rotating the READY search cursor. */
cart_pump_result_t cart_host_pump(cart_host_t *host,
                                  uint32_t insn_budget,
                                  uint32_t max_time_us);

#ifdef __cplusplus
}
#endif

#endif /* CARTOS_HOST_H */
