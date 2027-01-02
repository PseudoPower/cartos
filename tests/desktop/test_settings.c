#include "driver.h"
#include "mod_settings.h"

static hl_env_t        env;
static mod_settings_t *settings;
static uint16_t        svc_id;
static uint32_t        kept[CART_SETTING_LAST + 1], applied[CART_SETTING_LAST + 1], saves;
static bool            there[CART_SETTING_LAST + 1];

static bool load(void *ctx, uint32_t id, uint32_t *out)
{
    (void)ctx;
    *out = kept[id];
    return there[id];
}

static void save(void *ctx, uint32_t id, uint32_t value)
{
    (void)ctx;
    kept[id] = value;
    there[id] = true;
    ++saves;
}

static void apply(void *ctx, uint32_t id, uint32_t value)
{
    (void)ctx;
    applied[id] = value;
}

static cart_err_t get(uint32_t id, uint32_t *out)
{
    uint8_t req[CART_SETTINGS_GET_SIZE], resp[CART_SETTINGS_VALUE_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, id);
    size_t len = sizeof(resp);
    const cart_err_t err = drv_call(CART_SETTINGS_OP_GET, req, w.len, resp, &len);
    if (err == CART_OK) assert(cart_settings_u32_decode(resp, len, out));
    return err;
}

static uint32_t step(uint32_t id, int32_t way)
{
    uint8_t req[CART_SETTINGS_STEP_SIZE], resp[CART_SETTINGS_VALUE_SIZE];
    uint32_t out = 0u;
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_settings_step_encode(&w, id, way);
    size_t len = sizeof(resp);
    assert(drv_call(CART_SETTINGS_OP_STEP, req, w.len, resp, &len) == CART_OK);
    assert(cart_settings_u32_decode(resp, len, &out));
    return out;
}

static void told(uint32_t id, uint32_t value)
{
    uint32_t i = 0u, v = 0u;
    (void)hl_settle(&env);
    assert(cart_settings_event_decode(drv_last(CART_EV_SERVICE), svc_id, &i, &v) && i == id && v == value);
}

static void wire(void)
{
    static const uint8_t golden[] = {1, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF};
    uint8_t buf[8];
    uint32_t id;
    int32_t way;
    cart_wr_t w = cart_wr_init(buf, sizeof(buf));
    cart_settings_step_encode(&w, CART_SETTING_VOLUME, -1);
    assert(w.len == sizeof(golden) && memcmp(buf, golden, sizeof(golden)) == 0);
    for (size_t n = 0u; n <= sizeof(golden); ++n) assert(cart_settings_step_decode(golden, n, &id, &way) == (n == 8u));
    buf[4] = 0xFEu;
    assert(!cart_settings_step_decode(buf, 8u, &id, &way));
    assert(drv_call(CART_SETTINGS_OP_STEP, buf, 8u, NULL, NULL) == CART_ERR_INVALID);
    assert(drv_call(CART_SETTINGS_OP_GET, golden, 3u, NULL, NULL) == CART_ERR_INVALID);
    assert(drv_call(9u, golden, 4u, NULL, NULL) == CART_ERR_INVALID);
    size_t len = 3u;
    assert(drv_call(CART_SETTINGS_OP_GET, golden, 4u, buf, &len) == CART_ERR_OVERFLOW);
    assert(get(0u, &id) == CART_ERR_NOT_FOUND && get(99u, &id) == CART_ERR_NOT_FOUND);
    assert(get(CART_SETTING_VISUAL, &id) == CART_ERR_NOT_FOUND); /* not offered */
}

static void create(void)
{
    const mod_settings_cfg_t cfg = {
        .sys = &env.cfg.sys, .load = load, .save = save, .apply = apply,
        .offered = 1u << CART_SETTING_VOLUME | 1u << CART_SETTING_BRIGHTNESS | 1u << CART_SETTING_SCREEN_OFF |
                   1u << CART_SETTING_LIGHT | 1u << CART_SETTING_HAPTIC
    };
    assert(mod_settings_create(&cfg, &settings) == CART_OK);
}

int main(void)
{
    there[CART_SETTING_VOLUME] = there[CART_SETTING_BRIGHTNESS] = there[CART_SETTING_LIGHT] = true;
    kept[CART_SETTING_LIGHT] = 3u; /* of another firmware */
    kept[CART_SETTING_VOLUME] = 35u;    /* as an application may set it */
    kept[CART_SETTING_BRIGHTNESS] = 0u; /* never: one would see nothing */
    hl_init(&env, &drv_registry, "home", "home");
    hl_create(&env);
    create();
    assert(applied[CART_SETTING_VOLUME] == 35u && applied[CART_SETTING_BRIGHTNESS] == 80u &&
           applied[CART_SETTING_SCREEN_OFF] == 30u);
    const cart_service_t svc = mod_settings_service(settings);
    hl_register(&env, &svc, &svc_id);
    drv_begin(&env, CART_SETTINGS_SERVICE);
    hl_start(&env, "home");
    wire();

    uint32_t v = 0u;
    assert(get(CART_SETTING_VOLUME, &v) == CART_OK && v == 35u);
    assert(mod_settings_tick(settings) == UINT32_MAX);
    assert(step(CART_SETTING_VOLUME, 1) == 40u && applied[CART_SETTING_VOLUME] == 40u);
    told(CART_SETTING_VOLUME, 40u);
    mod_settings_note(settings, env.host, CART_SETTING_VOLUME, 35u);
    assert(step(CART_SETTING_VOLUME, -1) == 30u);
    for (uint32_t i = 0u; i < 5u; ++i) (void)step(CART_SETTING_VOLUME, -1);
    assert(mod_settings_get(settings, CART_SETTING_VOLUME) == 0u);
    for (uint32_t i = 0u; i < 12u; ++i) v = step(CART_SETTING_VOLUME, 1);
    assert(v == 100u);
    for (uint32_t i = 0u; i < 12u; ++i) v = step(CART_SETTING_BRIGHTNESS, -1);
    assert(v == 10u);
    assert(step(CART_SETTING_SCREEN_OFF, 1) == 60u && step(CART_SETTING_SCREEN_OFF, 1) == 0u &&
           step(CART_SETTING_SCREEN_OFF, 1) == 0u);
    assert(applied[CART_SETTING_HAPTIC] == 2u && step(CART_SETTING_HAPTIC, 1) == 3u && step(CART_SETTING_HAPTIC, 1) == 3u);
    for (uint32_t i = 0u; i < 4u; ++i) v = step(CART_SETTING_HAPTIC, -1);
    assert(v == 0u && applied[CART_SETTING_HAPTIC] == 0u);
    assert(applied[CART_SETTING_LIGHT] == 3u && step(CART_SETTING_LIGHT, -1) == 2u && step(CART_SETTING_LIGHT, -1) == 0u &&
           step(CART_SETTING_LIGHT, -1) == 0u && step(CART_SETTING_LIGHT, 1) == 2u);
    told(CART_SETTING_LIGHT, 2u);
    (void)step(CART_SETTING_SCREEN_OFF, -1);
    assert(step(CART_SETTING_SCREEN_OFF, 1) == 0u);
    told(CART_SETTING_SCREEN_OFF, 0u);

    /* Kept two seconds after the last change, all at once. */
    assert(saves == 0u && mod_settings_tick(settings) > 1900u);
    env.now_us += 1500000u;
    assert(mod_settings_step(settings, env.host, CART_SETTING_BRIGHTNESS, 1) == 20u); /* a key of the host */
    told(CART_SETTING_BRIGHTNESS, 20u);
    env.now_us += 1500000u;
    v = mod_settings_tick(settings);
    assert(v > 400u && v <= 500u && saves == 0u);
    env.now_us += 500000u;
    assert(mod_settings_tick(settings) == UINT32_MAX && saves == 5u && kept[CART_SETTING_HAPTIC] == 0u);
    assert(kept[CART_SETTING_VOLUME] == 100u && kept[CART_SETTING_BRIGHTNESS] == 20u &&
           kept[CART_SETTING_SCREEN_OFF] == 0u);
    (void)step(CART_SETTING_VOLUME, 1); /* no change, nothing to keep */
    assert(mod_settings_tick(settings) == UINT32_MAX);
    (void)step(CART_SETTING_VOLUME, -1);
    cart_host_shutdown(env.host);
    mod_settings_destroy(settings); /* the last one */
    assert(saves == 6u && kept[CART_SETTING_VOLUME] == 90u);
    create();
    assert(applied[CART_SETTING_VOLUME] == 90u && applied[CART_SETTING_BRIGHTNESS] == 20u &&
           applied[CART_SETTING_SCREEN_OFF] == 0u);
    mod_settings_destroy(settings);
    hl_finish(&env);
    return 0;
}
