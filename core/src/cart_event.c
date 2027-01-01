#include "cart_internal.h"

static void copy_event_clean(cart_event_t *dst, const cart_event_t *src)
{
    *dst = (cart_event_t){
        .type           = src->type,
        .source_svc_id  = src->source_svc_id,
        .target_app_gen = src->target_app_gen,
        .coalesce_key   = src->coalesce_key,
        .arg0           = src->arg0,
        .arg1           = src->arg1,
        .handle         = src->handle,
        .payload_len    = src->payload_len,
        .flags          = src->flags
    };
    if (src->payload_len > 0u) {
        memcpy(dst->payload, src->payload, src->payload_len);
    }
}

/* Allow-list, so an event type added later stays host-only until listed here. */
static bool is_postable(uint16_t type)
{
    switch (type) {
    case CART_EV_UI:
    case CART_EV_SERVICE:
    case CART_EV_KEY:
    case CART_EV_TIMER:
        return true;
    default:
        return false;
    }
}

cart_err_t cart_post_event(cart_host_t *host, const cart_event_t *ev)
{
    if (!host || !ev || !is_postable(ev->type)) return CART_ERR_INVALID;
    if (ev->payload_len > CART_EVENT_INLINE_MAX) return CART_ERR_OVERFLOW;

    cart_err_t err = CART_OK;
    bool should_wake = false;

    cart_lock(host);
    if (host->shutting_down) {
        err = CART_ERR_STALE;
    } else if (ev->target_app_gen != CART_APP_GEN_SYSTEM &&
               (!host->live_app_gen || ev->target_app_gen != host->live_app_gen)) {
        err = CART_ERR_STALE;
    } else {
        bool coalesced = false;
        if (ev->coalesce_key != 0u) {
            for (uint32_t i = 0; i < host->event_count; ++i) {
                const uint32_t idx = (host->event_head + i) % host->event_cap;
                cart_event_t *slot = &host->events[idx];
                if (slot->type == ev->type &&
                    slot->source_svc_id == ev->source_svc_id &&
                    slot->target_app_gen == ev->target_app_gen &&
                    slot->coalesce_key == ev->coalesce_key) {
                    copy_event_clean(slot, ev);
                    coalesced = true;
                    should_wake = true;
                    break;
                }
            }
        }
        if (!coalesced) {
            if (host->event_count >= host->event_cap) {
                err = CART_ERR_OVERFLOW;
            } else {
                const uint32_t tail = (host->event_head + host->event_count) % host->event_cap;
                copy_event_clean(&host->events[tail], ev);
                ++host->event_count;
                if (host->event_count > host->event_peak) {
                    host->event_peak = host->event_count;
                }
                should_wake = true;
            }
        }
    }
    cart_unlock(host);

    if (should_wake) cart_wake(host);
    return err;
}

void cart_event_filter_non_system_locked(cart_host_t *host)
{
    uint32_t write_off = 0u;
    for (uint32_t read_off = 0u; read_off < host->event_count; ++read_off) {
        const uint32_t r = (host->event_head + read_off) % host->event_cap;
        if (host->events[r].target_app_gen == CART_APP_GEN_SYSTEM) {
            const uint32_t w = (host->event_head + write_off) % host->event_cap;
            if (w != r) host->events[w] = host->events[r];
            ++write_off;
        }
    }
    host->event_count = write_off;
    if (host->event_count == 0u) host->event_head = 0u;
}

bool cart_event_has_queued_locked(const cart_host_t *host)
{
    return host->event_count > 0u;
}

bool cart_event_peek_locked(const cart_host_t *host, cart_event_t *out)
{
    if (host->event_count == 0u) return false;
    *out = host->events[host->event_head];
    return true;
}

bool cart_event_pop_locked(cart_host_t *host, cart_event_t *out)
{
    if (host->event_count == 0u) return false;
    *out = host->events[host->event_head];
    host->event_head = (host->event_head + 1u) % host->event_cap;
    --host->event_count;
    if (host->event_count == 0u) host->event_head = 0u;
    return true;
}
