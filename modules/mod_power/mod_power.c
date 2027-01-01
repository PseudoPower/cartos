#include "mod_power.h"

static uint64_t now_ms(const mod_power_t *p) { return p->sys.now_us(p->sys.ctx) / 1000u; }

void mod_power_init(mod_power_t *p, const mod_power_cfg_t *cfg)
{
    *p = (mod_power_t){
        .sys = *cfg->sys, .ctx = cfg->ctx, .read = cfg->read, .state = {CART_POWER_NO_BATTERY, 0u}
    };
    mod_power_used(p);
}

void mod_power_used(mod_power_t *p) { p->used_at = p->quiet_from = now_ms(p); }

void mod_power_dark(mod_power_t *p, bool dark) { p->dark = dark; }

cart_power_state_t mod_power_state(const mod_power_t *p) { return p->state; }

const char *mod_power_note(const cart_power_state_t *s)
{
    if ((s->flags & CART_POWER_FULL) != 0u) return "已充满";
    if ((s->flags & CART_POWER_CHARGING) != 0u) return "充电";
    return (s->flags & CART_POWER_EXTERNAL) != 0u ? "USB" : NULL;
}

uint32_t mod_power_lithium(uint32_t mv)
{
    static const uint16_t at[] = {3300u, 3600u, 3690u, 3740u, 3770u, 3800u, 3840u, 3900u, 3970u, 4050u, 4150u};
    if (mv <= at[0]) return 0u;
    for (uint32_t i = 1u; i <= 10u; ++i) {
        if (mv < at[i]) return (i - 1u) * 10u + (mv - at[i - 1u]) * 10u / ((uint32_t)at[i] - at[i - 1u]);
    }
    return 100u;
}

/* One per cent up and down is noise. */
static bool differs(const cart_power_state_t *a, const cart_power_state_t *b)
{
    if (a->flags != b->flags) return true;
    if (a->percent == b->percent) return false;
    if (a->percent > 100u || b->percent > 100u) return true;
    const uint32_t by = a->percent > b->percent ? a->percent - b->percent : b->percent - a->percent;
    return by > 1u || b->percent == 0u || b->percent == 100u;
}

static void look(mod_power_t *p, cart_host_t *host)
{
    cart_power_state_t s = {CART_POWER_NO_BATTERY, 0u};
    p->read(p->ctx, &s);
    const bool outside = (s.flags & CART_POWER_EXTERNAL) != 0u;
    if (s.percent > MOD_POWER_LOW_OVER || outside) {
        p->low_told = p->low = false;
    } else if (s.percent <= MOD_POWER_LOW && !p->low_told) {
        p->low = p->low_told = true;
    }
    if (p->looked && !differs(&p->state, &s)) return;
    p->looked = true;
    p->state = s;
    uint16_t svc_id = 0u;
    if (cart_bind_service(host, CART_POWER_SERVICE, CART_POWER_VERSION, &svc_id) != CART_OK) return;
    const cart_event_t ev = cart_power_event_encode(&s, svc_id);
    (void)cart_post_event(host, &ev);
}

bool mod_power_low(mod_power_t *p)
{
    const bool low = p->low;
    p->low = false;
    return low;
}

/* True when it is time, else makes wait no longer than until then. */
static bool over(uint64_t now, uint64_t from, uint64_t ms, uint32_t *wait)
{
    if (now - from >= ms) return true;
    const uint64_t left = ms - (now - from);
    if (left < *wait) *wait = (uint32_t)left;
    return false;
}

uint32_t mod_power_tick(mod_power_t *p, cart_host_t *host, const mod_power_rules_t *r, mod_power_due_t *due)
{
    const uint64_t now = now_ms(p);
    if (!p->looked || now >= p->look_at) {
        look(p, host);
        p->look_at = now + MOD_POWER_LOOK_MS;
    }
    uint32_t wait = (uint32_t)(p->look_at - now);
    const bool outside = (p->state.flags & CART_POWER_EXTERNAL) != 0u;
    if (r->busy || outside || p->awake_for != 0u) p->quiet_from = now;
    *due = MOD_POWER_NOTHING;
    if (!p->dark && r->screen_off_s != 0u && over(now, p->used_at, (uint64_t)r->screen_off_s * 1000u, &wait)) {
        *due = MOD_POWER_DARKEN;
    }
    if ((r->sleep_s != 0u && over(now, p->quiet_from, (uint64_t)r->sleep_s * 1000u, &wait)) ||
        (p->state.percent == 0u && !outside && over(now, p->used_at, MOD_POWER_EMPTY_MS, &wait))) {
        *due = MOD_POWER_SLEEP;
    }
    return *due != MOD_POWER_NOTHING ? 0u : wait;
}

static cart_err_t call_sync(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                            const uint8_t *req, size_t len, uint8_t *resp, size_t *resp_len)
{
    (void)host;
    mod_power_t *p = (mod_power_t *)ctx;
    cart_rd_t r = cart_rd_init(req, len);
    cart_wr_t w = cart_wr_init(resp, resp && resp_len ? *resp_len : 0u);
    if (op == CART_POWER_OP_GET) {
        if (len != 0u) return CART_ERR_INVALID;
        if (w.cap < CART_POWER_STATE_SIZE) return CART_ERR_OVERFLOW;
        cart_wr_u32(&w, p->state.percent);
        cart_wr_u32(&w, p->state.flags);
    } else if (op == CART_POWER_OP_AWAKE) {
        const uint32_t on = cart_rd_u32(&r);
        if (!cart_rd_done(&r) || on > 1u) return CART_ERR_INVALID;
        if (on != 0u) p->awake_for = account.app_gen;
        else if (p->awake_for == account.app_gen) p->awake_for = 0u;
    } else {
        return CART_ERR_INVALID;
    }
    if (resp_len) *resp_len = w.len;
    return CART_OK;
}

static void unload(void *ctx, cart_host_t *host, uint32_t gen)
{
    (void)host;
    mod_power_t *p = (mod_power_t *)ctx;
    if (p->awake_for == gen) p->awake_for = 0u;
}

cart_service_t mod_power_service(mod_power_t *p)
{
    return (cart_service_t){
        .name = CART_POWER_SERVICE, .version = CART_POWER_VERSION, .ctx = p,
        .call_sync = call_sync, .on_app_unload = unload
    };
}
