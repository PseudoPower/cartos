#include "driver.h"
#include "mod_power.h"

static hl_env_t           env;
static mod_power_t        power;
static cart_power_state_t supply = {85u, 0u};
static uint16_t           svc_id;

static void read_supply(void *ctx, cart_power_state_t *out)
{
    (void)ctx;
    *out = supply;
}

static mod_power_due_t after(uint32_t ms, uint32_t dark_s, uint32_t sleep_s, bool busy)
{
    mod_power_due_t due;
    env.now_us += (uint64_t)ms * 1000u;
    const uint32_t wait = mod_power_tick(&power, env.host, &(mod_power_rules_t){dark_s, sleep_s, busy}, &due);
    assert((wait == 0u) == (due != MOD_POWER_NOTHING) && wait <= MOD_POWER_LOOK_MS);
    return due;
}

static cart_err_t awake(uint32_t on)
{
    uint8_t req[CART_POWER_AWAKE_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, on);
    return drv_call(CART_POWER_OP_AWAKE, req, w.len, NULL, NULL);
}

static void service(void)
{
    uint8_t buf[CART_POWER_STATE_SIZE];
    size_t len = sizeof(buf);
    cart_power_state_t s;
    assert(drv_call(CART_POWER_OP_GET, NULL, 0u, buf, &len) == CART_OK);
    static const uint8_t golden[] = {85, 0, 0, 0, 0, 0, 0, 0};
    assert(len == sizeof(golden) && memcmp(buf, golden, len) == 0);
    for (size_t n = 0u; n <= len; ++n) assert(cart_power_state_decode(buf, n, &s) == (n == len));
    buf[0] = 101u;
    assert(!cart_power_state_decode(buf, len, &s));
    len = 7u;
    assert(drv_call(CART_POWER_OP_GET, NULL, 0u, buf, &len) == CART_ERR_OVERFLOW);
    assert(drv_call(CART_POWER_OP_AWAKE, buf, 3u, NULL, NULL) == CART_ERR_INVALID);
    assert(awake(2u) == CART_ERR_INVALID && drv_call(9u, NULL, 0u, NULL, NULL) == CART_ERR_INVALID);

    supply = (cart_power_state_t){70u, CART_POWER_EXTERNAL};
    (void)after(MOD_POWER_LOOK_MS, 0u, 0u, false);
    (void)hl_settle(&env);
    assert(cart_power_event_decode(drv_last(CART_EV_SERVICE), svc_id, &s) && s.percent == 70u &&
           s.flags == CART_POWER_EXTERNAL);
    const uint32_t events = drv_events(CART_EV_SERVICE);
    supply.percent = 71u; /* noise */
    (void)after(MOD_POWER_LOOK_MS, 0u, 0u, false);
    (void)hl_settle(&env);
    assert(drv_events(CART_EV_SERVICE) == events && mod_power_state(&power).percent == 70u);
}

static void rules(void)
{
    supply = (cart_power_state_t){85u, 0u};
    (void)after(MOD_POWER_LOOK_MS, 0u, 0u, false);
    mod_power_used(&power);
    assert(after(29000u, 30u, 600u, false) == MOD_POWER_NOTHING);
    assert(after(1000u, 30u, 600u, false) == MOD_POWER_DARKEN);
    mod_power_dark(&power, true);
    assert(after(560000u, 30u, 600u, false) == MOD_POWER_NOTHING);
    assert(after(10000u, 30u, 600u, false) == MOD_POWER_SLEEP);
    mod_power_used(&power);
    assert(after(900000u, 30u, 0u, false) == MOD_POWER_NOTHING); /* never */

    /* Music, a cable and an application put it off. Then the time starts anew. */
    mod_power_used(&power);
    assert(after(900000u, 30u, 600u, true) == MOD_POWER_NOTHING);
    assert(after(599000u, 30u, 600u, false) == MOD_POWER_NOTHING);
    assert(after(1000u, 30u, 600u, false) == MOD_POWER_SLEEP);
    mod_power_used(&power);
    supply.flags = CART_POWER_EXTERNAL;
    assert(after(900000u, 30u, 600u, false) == MOD_POWER_NOTHING);
    supply.flags = 0u;
    assert(after(MOD_POWER_LOOK_MS, 30u, 600u, false) == MOD_POWER_NOTHING);
    assert(awake(1u) == CART_OK && after(900000u, 30u, 600u, false) == MOD_POWER_NOTHING);
    assert(awake(0u) == CART_OK && after(600000u, 30u, 600u, false) == MOD_POWER_SLEEP);
    mod_power_used(&power);
    assert(awake(1u) == CART_OK);
    drv_launch("b"); /* it ends, and so does what it asked for */
    (void)hl_settle(&env);
    assert(after(600000u, 30u, 600u, false) == MOD_POWER_SLEEP);
}

static void low(void)
{
    mod_power_used(&power);
    mod_power_dark(&power, false);
    assert(!mod_power_low(&power));
    supply.percent = 10u;
    (void)after(MOD_POWER_LOOK_MS, 0u, 0u, true);
    assert(mod_power_low(&power) && !mod_power_low(&power));
    supply.percent = 14u;
    (void)after(MOD_POWER_LOOK_MS, 0u, 0u, true);
    supply.percent = 9u;
    (void)after(MOD_POWER_LOOK_MS, 0u, 0u, true);
    assert(!mod_power_low(&power));
    /* Empty: whatever goes on and whatever is set. */
    supply.percent = 0u;
    mod_power_used(&power);
    assert(after(MOD_POWER_LOOK_MS, 0u, 0u, true) == MOD_POWER_NOTHING);
    assert(after(MOD_POWER_EMPTY_MS, 0u, 0u, true) == MOD_POWER_SLEEP);
    supply.flags = CART_POWER_EXTERNAL;
    assert(after(MOD_POWER_EMPTY_MS, 0u, 0u, true) == MOD_POWER_NOTHING);
    supply = (cart_power_state_t){10u, 0u}; /* after the cable it is news again */
    (void)after(MOD_POWER_LOOK_MS, 0u, 0u, true);
    assert(mod_power_low(&power));
    /* Without a battery nothing is ever empty. */
    supply = (cart_power_state_t){CART_POWER_NO_BATTERY, 0u};
    assert(after(900000u, 0u, 0u, false) == MOD_POWER_NOTHING && !mod_power_low(&power));
}

int main(void)
{
    assert(mod_power_lithium(0u) == 0u && mod_power_lithium(3300u) == 0u && mod_power_lithium(3600u) == 10u &&
           mod_power_lithium(3820u) == 55u && mod_power_lithium(4150u) == 100u && mod_power_lithium(5000u) == 100u);
    for (uint32_t mv = 3000u; mv < 4300u; ++mv) assert(mod_power_lithium(mv) <= mod_power_lithium(mv + 1u));
    hl_init(&env, &drv_registry, "home", "home");
    hl_create(&env);
    mod_power_init(&power, &(mod_power_cfg_t){.sys = &env.cfg.sys, .read = read_supply});
    const cart_service_t svc = mod_power_service(&power);
    hl_register(&env, &svc, &svc_id);
    drv_begin(&env, CART_POWER_SERVICE);
    hl_start(&env, "home");
    (void)after(0u, 0u, 0u, false);
    service();
    rules();
    low();
    cart_host_shutdown(env.host);
    assert(cart_host_destroy(env.host) == CART_OK);
    return 0;
}
