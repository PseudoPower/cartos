#include "mod_settings.h"

typedef struct {
    const uint16_t *value; /* in the order of the steps */
    uint8_t         count;
    uint16_t        first;
    bool            round; /* after the last comes the first */
} choice_t;

static const uint16_t tens[] = {0u, 10u, 20u, 30u, 40u, 50u, 60u, 70u, 80u, 90u, 100u};
static const uint16_t light[] = {0u, 2u, 5u, 10u, 20u, 30u, 40u, 50u, 60u, 70u, 80u, 90u, 100u}; /* little is much in the dark */
static const uint16_t seconds[] = {15u, 30u, 60u, 0u};
static const uint16_t minutes[] = {300u, 600u, 1800u, 0u};
static const uint16_t styles[] = {0u, 1u};
static const uint16_t levels[] = {0u, 1u, 2u, 3u};

static const choice_t choice[CART_SETTING_LAST + 1] = {
    [CART_SETTING_VOLUME] = {tens, 11u, 50u, false},
    [CART_SETTING_BRIGHTNESS] = {&tens[1], 10u, 80u, false},
    [CART_SETTING_SCREEN_OFF] = {seconds, 4u, 30u, false},
    [CART_SETTING_VISUAL] = {styles, 2u, 0u, true},
    [CART_SETTING_SLEEP] = {minutes, 4u, 600u, false},
    [CART_SETTING_LIGHT] = {light, 13u, 0u, false},
    [CART_SETTING_WARMTH] = {tens, 11u, 50u, false},
    [CART_SETTING_HAPTIC] = {levels, 4u, 2u, false}
};

struct mod_settings {
    mod_settings_cfg_t cfg;
    cart_sys_hal_t     sys;
    uint32_t           value[CART_SETTING_LAST + 1];
    uint32_t           unsaved; /* bits */
    uint64_t           save_at;
};

static bool offered(const mod_settings_t *s, uint32_t id)
{
    return id != 0u && id <= CART_SETTING_LAST && (s->cfg.offered >> id & 1u) != 0u;
}

/* May have any value up to 100, set by other means. */
static bool is_free(uint32_t id)
{
    return id == CART_SETTING_VOLUME || id == CART_SETTING_LIGHT || id == CART_SETTING_WARMTH;
}

static uint32_t index_of(uint32_t id, uint32_t value)
{
    uint32_t i = 0u;
    while (i < choice[id].count && choice[id].value[i] != value) ++i;
    return i;
}

uint32_t mod_settings_get(const mod_settings_t *s, uint32_t id) { return offered(s, id) ? s->value[id] : 0u; }

void mod_settings_note(mod_settings_t *s, cart_host_t *host, uint32_t id, uint32_t value)
{
    if (!offered(s, id) || s->value[id] == value) return;
    s->value[id] = value;
    s->unsaved |= 1u << id;
    s->save_at = s->sys.now_us(s->sys.ctx) + (uint64_t)MOD_SETTINGS_SAVE_MS * 1000u;
    uint16_t svc_id = 0u;
    if (cart_bind_service(host, CART_SETTINGS_SERVICE, CART_SETTINGS_VERSION, &svc_id) != CART_OK) return;
    const cart_event_t ev = cart_settings_event_encode(id, value, svc_id);
    (void)cart_post_event(host, &ev);
}

uint32_t mod_settings_step(mod_settings_t *s, cart_host_t *host, uint32_t id, int way)
{
    if (!offered(s, id)) return 0u;
    const choice_t *c = &choice[id];
    uint32_t i = index_of(id, s->value[id]);
    if (i == c->count) { /* between two */
        i = 0u;
        while (i + 1u < c->count && c->value[i] < s->value[id]) ++i;
        if (way < 0 && i != 0u) --i;
    } else if (way > 0) {
        i = i + 1u < c->count ? i + 1u : c->round ? 0u : i;
    } else {
        i = i != 0u ? i - 1u : c->round ? c->count - 1u : 0u;
    }
    const uint32_t to = c->value[i];
    if (to == s->value[id]) return to;
    s->cfg.apply(s->cfg.ctx, id, to);
    mod_settings_note(s, host, id, to);
    return to;
}

static void save(mod_settings_t *s)
{
    for (uint32_t id = 1u; id <= CART_SETTING_LAST; ++id) {
        if ((s->unsaved >> id & 1u) != 0u && s->cfg.save) s->cfg.save(s->cfg.ctx, id, s->value[id]);
    }
    s->unsaved = 0u;
}

uint32_t mod_settings_tick(mod_settings_t *s)
{
    if (s->unsaved == 0u) return UINT32_MAX;
    const uint64_t now = s->sys.now_us(s->sys.ctx);
    if (now < s->save_at) return (uint32_t)((s->save_at - now + 999u) / 1000u);
    save(s);
    return UINT32_MAX;
}

static cart_err_t call_sync(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                            const uint8_t *req, size_t len, uint8_t *resp, size_t *resp_len)
{
    (void)account;
    mod_settings_t *s = (mod_settings_t *)ctx;
    uint32_t id = 0u;
    int32_t way = 0;
    if (op == CART_SETTINGS_OP_GET ? !cart_settings_u32_decode(req, len, &id)
                                   : op != CART_SETTINGS_OP_STEP || !cart_settings_step_decode(req, len, &id, &way)) {
        return CART_ERR_INVALID;
    }
    if (!offered(s, id)) return CART_ERR_NOT_FOUND;
    if (!resp || !resp_len || *resp_len < CART_SETTINGS_VALUE_SIZE) return CART_ERR_OVERFLOW;
    cart_wr_t w = cart_wr_init(resp, *resp_len);
    cart_wr_u32(&w, way != 0 ? mod_settings_step(s, host, id, way) : s->value[id]);
    *resp_len = w.len;
    return CART_OK;
}

cart_service_t mod_settings_service(mod_settings_t *s)
{
    return (cart_service_t){
        .name = CART_SETTINGS_SERVICE, .version = CART_SETTINGS_VERSION, .ctx = s, .call_sync = call_sync
    };
}

cart_err_t mod_settings_create(const mod_settings_cfg_t *cfg, mod_settings_t **out)
{
    if (!cfg || !cfg->sys || !cfg->sys->now_us || !cfg->apply || !out) return CART_ERR_INVALID;
    mod_settings_t *s = (mod_settings_t *)cfg->sys->alloc_fn(cfg->sys->ctx, sizeof(*s));
    if (!s) return CART_ERR_NOMEM;
    *s = (mod_settings_t){.cfg = *cfg, .sys = *cfg->sys};
    for (uint32_t id = 1u; id <= CART_SETTING_LAST; ++id) {
        if (!offered(s, id)) continue;
        uint32_t v = 0u;
        const bool kept = cfg->load && cfg->load(cfg->ctx, id, &v) &&
                          (index_of(id, v) < choice[id].count || (is_free(id) && v <= 100u));
        s->value[id] = kept ? v : choice[id].first;
        cfg->apply(cfg->ctx, id, s->value[id]);
    }
    *out = s;
    return CART_OK;
}

void mod_settings_destroy(mod_settings_t *s)
{
    if (!s) return;
    save(s);
    s->sys.free_fn(s->sys.ctx, s);
}
