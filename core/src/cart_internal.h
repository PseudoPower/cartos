#ifndef CARTOS_INTERNAL_H
#define CARTOS_INTERNAL_H

#include "cart_types_internal.h"
#include "cart_rules.h"
#include <string.h>

static inline void cart_lock(const cart_host_t *host)
{
    host->cfg.sys.lock_fn(host->cfg.sys.ctx);
}

static inline void cart_unlock(const cart_host_t *host)
{
    host->cfg.sys.unlock_fn(host->cfg.sys.ctx);
}

static inline void cart_wake(const cart_host_t *host)
{
    if (host->cfg.sys.wake_host_fn) host->cfg.sys.wake_host_fn(host->cfg.sys.ctx);
}

static inline uint64_t cart_now_us(const cart_host_t *host)
{
    return host->cfg.sys.now_us(host->cfg.sys.ctx);
}

static inline void cart_drop_async_resource(cart_async_resource_t *res)
{
    if (!res) return;
    if (res->type_id != CART_TYPE_NONE && res->ptr && res->dtor) {
        cart_handle_dtor_fn dtor = res->dtor;
        void *ptr = res->ptr;
        void *ctx = res->dtor_ctx;
        *res = (cart_async_resource_t){0};
        dtor(ptr, ctx);
    } else {
        *res = (cart_async_resource_t){0};
    }
}

/* Internal module entry points */
void       cart_handle_init_table(cart_host_t *host);
cart_err_t cart_handle_release_app(cart_host_t *host, cart_handle_t h);
void       cart_handle_reap_scope(cart_host_t *host, cart_scope_t scope);

void       cart_event_filter_non_system_locked(cart_host_t *host);
bool       cart_event_has_queued_locked(const cart_host_t *host);
bool       cart_event_peek_locked(const cart_host_t *host, cart_event_t *out);
bool       cart_event_pop_locked(cart_host_t *host, cart_event_t *out);

cart_err_t cart_async_reserve_slot(cart_host_t *host,
                                   uint16_t svc_id,
                                   uint32_t *out_slot_idx,
                                   uint32_t *out_app_gen,
                                   uint32_t *out_req_id);
void       cart_async_rollback_slot(cart_host_t *host,
                                    uint32_t slot_idx,
                                    uint32_t app_gen,
                                    uint32_t req_id);
bool       cart_async_has_ready_locked(const cart_host_t *host);
bool       cart_async_prepare_ready(cart_host_t *host, cart_event_t *out_ev, uint32_t *out_idx);
bool       cart_async_materialize_ready(cart_host_t *host, uint32_t idx, cart_event_t *out_ev);
bool       cart_async_commit_ready(cart_host_t *host, uint32_t idx, uint64_t pump_deadline,
                                  cart_event_t *out_ev, bool *expired);
bool       cart_async_ready_slot_locked(const cart_host_t *host, uint32_t idx);
void       cart_async_reap_all(cart_host_t *host);

cart_err_t cart_service_check_dep(const cart_host_t *host,
                                  const char *app_id,
                                  const char *svc_name,
                                  uint16_t major_ver,
                                  uint16_t *out_svc_id,
                                  uint16_t *out_highest_ver);

#endif /* CARTOS_INTERNAL_H */
