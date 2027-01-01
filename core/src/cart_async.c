#include "cart_internal.h"

cart_err_t cart_async_reserve_slot(cart_host_t *host,
                                   uint16_t svc_id,
                                   uint32_t *out_slot_idx,
                                   uint32_t *out_app_gen,
                                   uint32_t *out_req_id)
{
    cart_err_t err = CART_ERR_BUSY;

    cart_lock(host);
    if (host->shutting_down || !host->live_app_gen) {
        err = CART_ERR_STALE;
    } else {
        for (uint32_t i = 0; i < host->async_cap; ++i) {
            cart_async_slot_t *s = &host->async_slots[i];
            if (s->state != CART_ASYNC_FREE) continue;
            uint32_t req_id = host->next_req_id + 1u;
            if (!req_id) req_id = 1u;
            host->next_req_id = req_id;

            *s = (cart_async_slot_t){
                .app_gen    = host->live_app_gen,
                .req_id     = req_id,
                .source_svc = svc_id,
                .state      = (uint8_t)CART_ASYNC_INFLIGHT,
                .status     = CART_OK
            };
            ++host->async_used;
            if (host->async_used > host->async_peak) host->async_peak = host->async_used;

            *out_slot_idx = i;
            *out_app_gen = s->app_gen;
            *out_req_id = req_id;
            err = CART_OK;
            break;
        }
    }
    cart_unlock(host);
    return err;
}

void cart_async_rollback_slot(cart_host_t *host,
                              uint32_t slot_idx,
                              uint32_t app_gen,
                              uint32_t req_id)
{
    cart_lock(host);
    if (slot_idx < host->async_cap) {
        cart_async_slot_t *s = &host->async_slots[slot_idx];
        if (s->state == CART_ASYNC_INFLIGHT &&
            s->app_gen == app_gen &&
            s->req_id == req_id) {
            *s = (cart_async_slot_t){0};
            if (host->async_used > 0u) --host->async_used;
        }
    }
    cart_unlock(host);
}

cart_err_t cart_complete_async(cart_host_t *host,
                               uint32_t app_gen,
                               uint32_t req_id,
                               cart_err_t status,
                               const uint8_t *payload,
                               size_t payload_len,
                               const cart_async_resource_t *resource)
{
    cart_async_resource_t to_drop = {0};
    const bool has_res = (resource && resource->type_id != CART_TYPE_NONE && resource->ptr != NULL);
    if (!host) {
        if (has_res) {
            to_drop = *resource;
            cart_drop_async_resource(&to_drop);
        }
        return CART_ERR_INVALID;
    }

    cart_err_t ret = CART_ERR_STALE;
    bool should_wake = false;

    cart_lock(host);
    if (!host->shutting_down && app_gen != 0u && app_gen == host->live_app_gen && req_id != 0u) {
        for (uint32_t i = 0; i < host->async_cap; ++i) {
            cart_async_slot_t *s = &host->async_slots[i];
            if (s->state != CART_ASYNC_INFLIGHT || s->app_gen != app_gen || s->req_id != req_id) {
                continue;
            }
            if (payload_len > CART_EVENT_INLINE_MAX || (payload_len > 0u && !payload)) {
                s->status = CART_ERR_OVERFLOW;
                s->payload_len = 0u;
                s->resource = (cart_async_resource_t){0};
                s->state = (uint8_t)CART_ASYNC_READY;
                if (has_res) to_drop = *resource;
                ret = CART_ERR_OVERFLOW;
                should_wake = true;
            } else {
                s->status = status;
                s->payload_len = (uint8_t)payload_len;
                if (payload_len > 0u) memcpy(s->payload, payload, payload_len);
                if (has_res && status == CART_OK) {
                    s->resource = *resource;
                } else {
                    s->resource = (cart_async_resource_t){0};
                    if (has_res) to_drop = *resource;
                }
                s->state = (uint8_t)CART_ASYNC_READY;
                ret = CART_OK;
                should_wake = true;
            }
            break;
        }
    }
    if (ret == CART_ERR_STALE && has_res) {
        to_drop = *resource;
    }
    cart_unlock(host);

    cart_drop_async_resource(&to_drop);
    if (should_wake) cart_wake(host);
    return ret;
}

bool cart_async_has_ready_locked(const cart_host_t *host)
{
    if (!host->live_app_gen) return false;
    for (uint32_t i = 0; i < host->async_cap; ++i) {
        const cart_async_slot_t *s = &host->async_slots[i];
        if (s->state == CART_ASYNC_READY && s->app_gen == host->live_app_gen) {
            return true;
        }
    }
    return false;
}

static void fill_ready_event(const cart_async_slot_t *s, cart_event_t *out_ev)
{
    *out_ev = (cart_event_t){
        .type           = CART_EV_ASYNC_DONE,
        .source_svc_id  = s->source_svc,
        .target_app_gen = s->app_gen,
        .arg0           = s->req_id,
        .arg1           = (int32_t)s->status,
        .handle         = CART_HANDLE_INVALID,
        .payload_len    = s->payload_len,
        .flags          = CART_EV_FLAG_NONE
    };
    if (s->payload_len > 0u) {
        memcpy(out_ev->payload, s->payload, s->payload_len);
    }
}

/* Keep the READY slot until commit. A full handle table is converted in place
 * to a resource-free NOMEM result so a later deadline miss does not lose it. */
bool cart_async_prepare_ready(cart_host_t *host, cart_event_t *out_ev, uint32_t *out_idx)
{
    cart_async_resource_t res = {0};
    uint32_t idx = 0u;
    bool found = false;
    bool need_dtor = false;

    cart_lock(host);
    if (host->live_app_gen != 0u) {
        for (uint32_t k = 0; k < host->async_cap; ++k) {
            idx = (host->async_cursor + k) % host->async_cap;
            cart_async_slot_t *s = &host->async_slots[idx];
            if (s->state != CART_ASYNC_READY || s->app_gen != host->live_app_gen) {
                continue;
            }
            found = true;
            if (s->resource.type_id != CART_TYPE_NONE &&
                s->resource.ptr != NULL &&
                host->handle_free_head == CART_HANDLE_FREE_NONE) {
                res = s->resource;
                s->resource = (cart_async_resource_t){0};
                s->status = CART_ERR_NOMEM;
                need_dtor = true;
            }
            fill_ready_event(s, out_ev);
            if (host->ready_mat_handle != CART_HANDLE_INVALID && host->ready_mat_idx == idx) {
                out_ev->handle = host->ready_mat_handle;
                if (host->ready_mat_type == CART_TYPE_BLOB) {
                    out_ev->flags |= CART_EV_FLAG_PAYLOAD_BLOB;
                }
            }
            break;
        }
    }
    cart_unlock(host);

    if (!found) return false;
    *out_idx = idx;
    if (need_dtor) cart_drop_async_resource(&res);
    return true;
}

bool cart_async_ready_slot_locked(const cart_host_t *host, uint32_t idx)
{
    if (idx >= host->async_cap || host->live_app_gen == 0u) return false;
    const cart_async_slot_t *s = &host->async_slots[idx];
    return s->state == CART_ASYNC_READY && s->app_gen == host->live_app_gen;
}

/* Create the handle, or convert to NOMEM, while the slot stays READY. */
bool cart_async_materialize_ready(cart_host_t *host, uint32_t idx, cart_event_t *out_ev)
{
    cart_async_resource_t res = {0};
    bool found = false;
    bool need_handle = false;

    cart_lock(host);
    if (cart_async_ready_slot_locked(host, idx)) {
        cart_async_slot_t *s = &host->async_slots[idx];
        found = true;
        fill_ready_event(s, out_ev);
        if (host->ready_mat_handle != CART_HANDLE_INVALID && host->ready_mat_idx == idx) {
            out_ev->handle = host->ready_mat_handle;
            if (host->ready_mat_type == CART_TYPE_BLOB) {
                out_ev->flags |= CART_EV_FLAG_PAYLOAD_BLOB;
            }
        } else if (s->resource.type_id != CART_TYPE_NONE && s->resource.ptr != NULL) {
            res = s->resource;
            s->resource.ptr = NULL;
            s->resource.dtor = NULL;
            s->resource.dtor_ctx = NULL;
            need_handle = true;
        }
    }
    cart_unlock(host);

    if (!found) return false;
    if (!need_handle) return true;

    const cart_handle_t h = cart_handle_create(host, res.type_id, CART_SCOPE_APP,
                                               res.ptr, res.dtor, res.dtor_ctx);
    if (h == CART_HANDLE_INVALID) {
        cart_drop_async_resource(&res);
        cart_lock(host);
        if (cart_async_ready_slot_locked(host, idx)) {
            host->async_slots[idx].status = CART_ERR_NOMEM;
            host->async_slots[idx].resource = (cart_async_resource_t){0};
        }
        cart_unlock(host);
        out_ev->arg1 = (int32_t)CART_ERR_NOMEM;
        out_ev->handle = CART_HANDLE_INVALID;
        return true;
    }

    host->ready_mat_handle = h;
    host->ready_mat_idx = idx;
    host->ready_mat_type = res.type_id;
    out_ev->handle = h;
    if (res.type_id == CART_TYPE_BLOB) {
        out_ev->flags |= CART_EV_FLAG_PAYLOAD_BLOB;
    }
    return true;
}

bool cart_async_commit_ready(cart_host_t *host, uint32_t idx, uint64_t pump_deadline,
                            cart_event_t *out_ev, bool *expired)
{
    bool found = false;
    *expired = false;

    cart_lock(host);
    if (cart_async_ready_slot_locked(host, idx)) {
        const uint64_t now = cart_now_us(host);
        if (pump_deadline && now >= pump_deadline) {
            *expired = true;
        } else {
            fill_ready_event(&host->async_slots[idx], out_ev);
            if (host->ready_mat_handle != CART_HANDLE_INVALID && host->ready_mat_idx == idx) {
                out_ev->handle = host->ready_mat_handle;
                if (host->ready_mat_type == CART_TYPE_BLOB) {
                    out_ev->flags |= CART_EV_FLAG_PAYLOAD_BLOB;
                }
            }
            host->async_slots[idx] = (cart_async_slot_t){0};
            if (host->async_used > 0u) --host->async_used;
            host->async_cursor = (idx + 1u) % host->async_cap;
            host->ready_mat_handle = CART_HANDLE_INVALID;
            host->ready_mat_idx = 0u;
            host->ready_mat_type = CART_TYPE_NONE;
            found = true;
        }
    }
    cart_unlock(host);
    return found;
}

void cart_async_reap_all(cart_host_t *host)
{
    for (;;) {
        cart_async_resource_t res = {0};
        bool drop_one = false;

        cart_lock(host);
        for (uint32_t i = 0; i < host->async_cap; ++i) {
            cart_async_slot_t *s = &host->async_slots[i];
            if (s->state == CART_ASYNC_FREE) continue;
            if (s->state == CART_ASYNC_READY &&
                s->resource.type_id != CART_TYPE_NONE &&
                s->resource.ptr != NULL) {
                res = s->resource;
                drop_one = true;
            }
            *s = (cart_async_slot_t){0};
            if (host->async_used > 0u) --host->async_used;
            if (drop_one) break;
        }
        cart_unlock(host);

        if (!drop_one) break;
        cart_drop_async_resource(&res);
    }
    host->async_cursor = 0u;
}
