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
CHECK(sizeof(cart_manifest_t) == 888, "single host-owned inspect scratch");

CHECK(sizeof(cart_resource_req_t) == 8, "minimum and preferred host memory");
CHECK(offsetof(cart_manifest_t, resources) == 880, "append resource requirements");
CHECK(sizeof(cart_mem_ticket_t) == 8, "opaque memory ticket");

#ifndef __cplusplus
typedef cart_err_t (*check_fn)(const cart_host_t *, const char *, const cart_manifest_t *,
                               bool, cart_preflight_diag_t *, cart_preflight_visit_fn, void *, uint32_t *);
typedef void (*visit_fn)(void *, const cart_preflight_diag_t *, bool);
typedef cart_err_t (*sync_fn)(void *, cart_host_t *, cart_mem_account_t, uint16_t,
                              const uint8_t *, size_t, uint8_t *, size_t *);
typedef cart_err_t (*async_fn)(void *, cart_host_t *, cart_mem_account_t, uint32_t,
                               uint16_t, const uint8_t *, size_t);
CHECK(_Generic(((cart_service_t *)0)->call_sync, sync_fn: 1, default: 0), "sync account");
CHECK(_Generic(((cart_service_t *)0)->call_async, async_fn: 1, default: 0), "async account");
CHECK(_Generic(&cart_host_check_manifest, check_fn: 1, default: 0), "target ID, visitor and grant");
CHECK(_Generic((cart_preflight_visit_fn)0, visit_fn: 1, default: 0), "optional flag");
#endif

#if UINTPTR_MAX == UINT32_MAX
#include "cart_mem_internal.h"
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
     (jobs) * sizeof(planned_async_t) + CART_SERVICE_CAP * sizeof(const cart_service_t *) + \
     sizeof(cart_manifest_t) + sizeof(cart_mem_ledger_t) + 2048u)
CHECK(PLANNED_BYTES(256, 64, 16) <= 20u * 1024u, "ILP32 Core budget");
#ifdef __riscv
CHECK(sizeof(cart_mem_entry_t) == 24, "RV32 reservation slot");
CHECK(sizeof(cart_mem_ledger_t) == 1616, "RV32 embedded memory ledger");
CHECK(PLANNED_BYTES(256, 64, 16) == 17224, "default Core model");
CHECK(PLANNED_BYTES(64, 16, 8) == 8200, "small Core model");
#endif
#endif
