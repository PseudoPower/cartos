#include "mod_timer.h"

#include <string.h>

typedef struct {
    uint64_t due, period; /* microseconds, period 0 for a one-shot */
    uint32_t id, fired;
} slot_t;

struct mod_timer {
    cart_sys_hal_t sys;
    cart_host_t *host;
    cart_mem_account_t account;
    cart_mem_ticket_t ticket;
    slot_t slots[CART_TIMER_MAX_SLOTS];
};

_Static_assert(sizeof(((mod_timer_t *)0)->slots) <= MOD_TIMER_APP_BYTES, "slot budget");

static void release_idle(mod_timer_t *t)
{
    if (!t->ticket) return;
    for (size_t i = 0; i < CART_TIMER_MAX_SLOTS; ++i) {
        if (t->slots[i].id) return;
    }
    (void)cart_mem_release(cart_host_memory(t->host), t->ticket);
    t->ticket = 0u;
}

static void cancel(mod_timer_t *t, uint32_t id)
{
    for (size_t i = 0; i < CART_TIMER_MAX_SLOTS; ++i) {
        if (!id || t->slots[i].id == id) t->slots[i].id = 0u;
    }
    release_idle(t);
}

static uint64_t after(uint64_t now, uint64_t delta)
{
    return UINT64_MAX - now < delta ? UINT64_MAX : now + delta;
}

static cart_err_t arm(mod_timer_t *t, cart_host_t *host, cart_mem_account_t account, const cart_timer_set_t *s)
{
    slot_t *slot = NULL;
    for (size_t i = 0; i < CART_TIMER_MAX_SLOTS; ++i) {
        if (t->slots[i].id == s->id) {
            slot = &t->slots[i];
            break;
        }
        if (!t->slots[i].id) slot = &t->slots[i];
    }
    if (!slot) return CART_ERR_QUOTA;
    if (!t->ticket) {
        cart_mem_ledger_t *ledger = cart_host_memory(host);
        cart_mem_ticket_t ticket;
        cart_err_t err = cart_mem_reserve(ledger, account, MOD_TIMER_APP_BYTES, &ticket);
        if (err != CART_OK) return err;
        err = cart_mem_commit(ledger, ticket, MOD_TIMER_APP_BYTES);
        if (err != CART_OK) {
            (void)cart_mem_release(ledger, ticket);
            return err;
        }
        t->host = host;
        t->account = account;
        t->ticket = ticket;
    }
    const uint64_t delay = (uint64_t)s->period_ms * 1000u;
    *slot = (slot_t){.id = s->id, .due = after(t->sys.now_us(t->sys.ctx), delay),
                     .period = s->flags & CART_TIMER_FLAG_REPEAT ? delay : 0u};
    return CART_OK;
}

static cart_err_t timer_call(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                             const uint8_t *req, size_t req_len, uint8_t *resp, size_t *resp_io_len)
{
    mod_timer_t *t = (mod_timer_t *)ctx;
    if (op == CART_TIMER_OP_NOW_MS) {
        if (req_len || !resp || !resp_io_len) return CART_ERR_INVALID;
        cart_wr_t w = cart_wr_init(resp, *resp_io_len);
        cart_timer_now_encode(&w, t->sys.now_us(t->sys.ctx) / 1000u);
        if (w.bad) return CART_ERR_OVERFLOW;
        *resp_io_len = w.len;
        return CART_OK;
    }
    if (resp_io_len) *resp_io_len = 0u;
    if (op == CART_TIMER_OP_SET) {
        cart_timer_set_t s;
        if (!cart_timer_set_decode(req, req_len, &s)) return CART_ERR_INVALID;
        return arm(t, host, account, &s);
    }
    uint32_t id;
    if (op != CART_TIMER_OP_CANCEL || !cart_timer_cancel_decode(req, req_len, &id)) return CART_ERR_INVALID;
    cancel(t, id);
    return CART_OK;
}

static void unload(void *ctx, cart_host_t *host, uint32_t gen)
{
    (void)host;
    mod_timer_t *t = (mod_timer_t *)ctx;
    if (t->account.app_gen == gen) cancel(t, 0u);
}

uint32_t mod_timer_tick(mod_timer_t *t)
{
    if (!t->ticket) return UINT32_MAX;
    const uint64_t now = t->sys.now_us(t->sys.ctx);
    uint32_t wait = UINT32_MAX;
    for (size_t i = 0; i < CART_TIMER_MAX_SLOTS; ++i) {
        slot_t *s = &t->slots[i];
        if (!s->id) continue;
        if (now < s->due) {
            const uint32_t ms = (uint32_t)((s->due - now + 999u) / 1000u);
            if (ms < wait) wait = ms;
            continue;
        }
        /* Leave due and fired untouched on overflow. Retrying recomputes
         * the pending count from the same deadline, without double counting. */
        const uint64_t n = s->period ? 1u + (now - s->due) / s->period : 1u;
        const uint64_t sum = s->fired + n;
        const cart_event_t ev = {
            .type = CART_EV_TIMER, .source_svc_id = t->account.svc_id,
            .target_app_gen = t->account.app_gen, .coalesce_key = s->id, .arg0 = s->id,
            .arg1 = sum > INT32_MAX ? INT32_MAX : (int32_t)sum
        };
        const cart_err_t err = cart_post_event(t->host, &ev);
        if (err == CART_ERR_OVERFLOW) {
            if (wait > 10u) wait = 10u;
            continue;
        }
        if (err == CART_OK) wait = 0u;
        if (err != CART_OK || !s->period || now == UINT64_MAX) {
            s->id = 0u;
        } else {
            s->fired = (uint32_t)ev.arg1;
            s->due = after(n > 1u ? now : s->due, s->period);
        }
    }
    release_idle(t);
    return wait;
}

cart_err_t mod_timer_create(const cart_sys_hal_t *sys, mod_timer_t **out)
{
    if (!sys || !sys->alloc_fn || !sys->free_fn || !sys->now_us || !out) return CART_ERR_INVALID;
    *out = (mod_timer_t *)sys->alloc_fn(sys->ctx, sizeof(mod_timer_t));
    if (!*out) return CART_ERR_NOMEM;
    **out = (mod_timer_t){.sys = *sys};
    return CART_OK;
}

void mod_timer_destroy(mod_timer_t *t)
{
    if (t) t->sys.free_fn(t->sys.ctx, t);
}

cart_service_t mod_timer_service(mod_timer_t *t)
{
    return (cart_service_t){.name = CART_TIMER_SERVICE, .version = CART_TIMER_VERSION, .ctx = t,
                            .call_sync = timer_call, .on_app_unload = unload};
}
