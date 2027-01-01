/* Compile as C11 and C++11/17. No runtime or target libc required. */
#include "cart_host.h"
#include "cart_host.h"

#ifdef __cplusplus
#define CHECK static_assert
#define ALIGNOF alignof
#else
#define CHECK _Static_assert
#define ALIGNOF _Alignof
#endif

CHECK(sizeof(cart_event_t) == 92, "FIFO slot size");
CHECK(ALIGNOF(cart_event_t) == 4, "event alignment");
CHECK(offsetof(cart_event_t, payload) == 28, "event payload offset");
CHECK(sizeof(cart_launch_fail_payload_t) == 64, "one inline launch diagnostic");
CHECK(sizeof(cart_launch_fail_payload_t) == CART_EVENT_INLINE_MAX, "payload capacity");
CHECK(offsetof(cart_launch_fail_payload_t, detail_name) == 40, "diagnostic name");
CHECK(sizeof(cart_svc_dep_t) == 26, "service dependency layout");
CHECK(sizeof(cart_manifest_t) == 880, "single host-owned inspect scratch");

#ifndef __cplusplus
typedef cart_err_t (*check_fn)(const cart_host_t *, const char *, const cart_manifest_t *,
                               bool, cart_preflight_diag_t *, cart_preflight_visit_fn, void *);
typedef void (*visit_fn)(void *, const cart_preflight_diag_t *, bool);
CHECK(_Generic(&cart_host_check_manifest, check_fn: 1, default: 0), "target ID and visitor");
CHECK(_Generic((cart_preflight_visit_fn)0, visit_fn: 1, default: 0), "optional flag");
#endif

#if UINTPTR_MAX == UINT32_MAX
/* Design §5.1 estimates, not the measured size of an implemented host.
 * Replace these models with private slot types when M1 provides them. */
typedef struct {
    void *ptr;
    cart_handle_dtor_fn dtor;
    void *ctx;
    uint16_t gen, type, next_free;
    uint8_t scope, flags;
} planned_handle_t;

typedef struct {
    uint32_t app_gen, req_id;
    uint16_t source;
    uint8_t state, len;
    cart_err_t status;
    cart_async_resource_t resource;
    uint8_t payload[CART_EVENT_INLINE_MAX];
} planned_async_t;

CHECK(sizeof(planned_handle_t) == 20, "planned RV32 handle");
CHECK(sizeof(cart_async_resource_t) == 16, "RV32 transferred resource");
CHECK(sizeof(planned_async_t) == 96, "planned RV32 completion");
#define PLANNED_BYTES(handles, events, jobs) \
    ((handles) * sizeof(planned_handle_t) + (events) * sizeof(cart_event_t) + \
     (jobs) * sizeof(planned_async_t) + 32u * sizeof(const cart_service_t *) + \
     sizeof(cart_manifest_t) + 2048u)
CHECK(PLANNED_BYTES(256, 64, 16) == 15600, "default Core model");
CHECK(PLANNED_BYTES(64, 16, 8) == 6576, "small Core model");
#endif
