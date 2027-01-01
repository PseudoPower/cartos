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

CHECK(sizeof(cart_handle_t) == 4, "handle ID size");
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
CHECK((size_t)64u <= SIZE_MAX / sizeof(cart_event_t), "default FIFO byte count fits size_t");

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

#if UINTPTR_MAX == UINT32_MAX
#include "cart_types_internal.h"
/* Real M1 private slot and host sizes on ILP32 targets. */
CHECK(sizeof(cart_handle_entry_t) == 20, "real RV32 handle slot");
CHECK(sizeof(cart_async_resource_t) == 16, "RV32 transferred resource");
CHECK(sizeof(cart_async_slot_t) == 100, "real RV32 async completion slot");
CHECK((size_t)256u <= SIZE_MAX / sizeof(cart_handle_entry_t), "default handle table fits ILP32 size_t");
CHECK((size_t)64u <= SIZE_MAX / sizeof(cart_event_t), "default FIFO fits ILP32 size_t");
CHECK((size_t)16u <= SIZE_MAX / sizeof(cart_async_slot_t), "default async table fits ILP32 size_t");
CHECK(!((size_t)UINT32_MAX <= SIZE_MAX / sizeof(cart_event_t)), "UINT32_MAX FIFO slots overflow ILP32");
CHECK(!((size_t)UINT32_MAX <= SIZE_MAX / sizeof(cart_async_slot_t)), "UINT32_MAX async slots overflow ILP32");
#define REAL_CORE_BYTES(handles, events, jobs) \
    (sizeof(struct cart_host) + (handles) * sizeof(cart_handle_entry_t) + \
     (events) * sizeof(cart_event_t) + (jobs) * sizeof(cart_async_slot_t))
CHECK(REAL_CORE_BYTES(256u, 64u, 16u) <= 20u * 1024u, "real ILP32 Core budget <= 20 KiB");
#ifdef __riscv
CHECK(sizeof(cart_mem_entry_t) == 24, "RV32 reservation slot");
CHECK(sizeof(cart_mem_ledger_t) == 1616, "RV32 embedded memory ledger");
CHECK(REAL_CORE_BYTES(64u, 16u, 8u) <= 10u * 1024u, "real small RV32 Core budget <= 10 KiB");
#endif
#endif

#ifndef CARTOS_CONTRACTS_OBJ_ONLY
int main(void) { return 0; }
#endif
#endif
