#include "driver.h"
#include "mod_timer.h"

static hl_env_t env;
static mod_timer_t *timer;
static uint16_t svc_id;

static cart_err_t set(uint32_t id, uint32_t ms, uint32_t flags)
{
    uint8_t buf[CART_TIMER_SET_SIZE];
    cart_wr_t w = cart_wr_init(buf, sizeof(buf));
    cart_timer_set_encode(&w, &(cart_timer_set_t){id, ms, flags});
    return drv_call(CART_TIMER_OP_SET, buf, w.len, NULL, NULL);
}

static void stop(uint32_t id)
{
    uint8_t buf[CART_TIMER_CANCEL_SIZE];
    cart_wr_t w = cart_wr_init(buf, sizeof(buf));
    cart_timer_cancel_encode(&w, id);
    assert(drv_call(CART_TIMER_OP_CANCEL, buf, w.len, NULL, NULL) == CART_OK);
}

static void charged(uint32_t bytes)
{
    cart_mem_stats_t m;
    assert(cart_mem_snapshot(cart_host_memory(env.host), &m) == CART_OK);
    assert(m.app_pool.reserved_bytes == 0u && m.app_pool.committed_bytes == bytes);
}

static void wire(void)
{
    uint8_t buf[] = {3,0,0,0, 10,0,0,0, 1,0,0,0};
    cart_timer_set_t s;
    uint32_t id;
    uint64_t ms;
    for (size_t n = 0; n <= sizeof(buf); ++n) {
        assert(cart_timer_set_decode(buf, n, &s) == (n == 12u));
        assert(cart_timer_cancel_decode(buf, n, &id) == (n == 4u));
        assert(cart_timer_now_decode(buf, n, &ms) == (n == 8u));
    }
    assert(s.id == 3u && s.period_ms == 10u && s.flags == 1u);
    assert(set(0u, 10u, 0u) == CART_ERR_INVALID);
    assert(set(1u, 0u, 0u) == CART_ERR_INVALID);
    assert(set(1u, CART_TIMER_MAX_MS + 1u, 0u) == CART_ERR_INVALID);
    assert(set(1u, 10u, 2u) == CART_ERR_INVALID);
    size_t len = 7u;
    assert(drv_call(CART_TIMER_OP_NOW_MS, NULL, 0u, buf, &len) == CART_ERR_OVERFLOW);
    len = sizeof(buf);
    env.now_us = UINT64_C(12345678901234);
    assert(drv_call(CART_TIMER_OP_NOW_MS, NULL, 0u, buf, &len) == CART_OK);
    assert(cart_timer_now_decode(buf, len, &ms) && ms == UINT64_C(12345678901));
    charged(0u);
}

static void expect(uint32_t events, uint32_t id, uint32_t count)
{
    (void)hl_settle(&env);
    assert(drv_events(CART_EV_TIMER) == events);
    const cart_event_t *ev = drv_last(CART_EV_TIMER);
    uint32_t got, n;
    assert(cart_timer_event_decode(ev, svc_id, &got, &n) && got == id && n == count);
    assert(!cart_timer_event_decode(ev, 0u, &got, &n));
}

static void deadlines(void)
{
    assert(mod_timer_tick(timer) == UINT32_MAX);
    assert(set(2u, 20u, 0u) == CART_OK);
    charged(MOD_TIMER_APP_BYTES);
    assert(mod_timer_tick(timer) == 19u);
    env.now_us += 18999u;
    assert(mod_timer_tick(timer) == 1u);
    ++env.now_us;
    hl_post(&env, CART_EV_UI, 0u, 0);
    assert(mod_timer_tick(timer) == 10u);
    (void)hl_settle(&env);
    assert(drv_events(CART_EV_TIMER) == 0u);
    assert(mod_timer_tick(timer) == 0u);
    expect(1u, 2u, 1u);
    charged(0u);

    assert(set(5u, 100u, 1u) == CART_OK);
    assert(set(5u, 10u, 1u) == CART_OK);
    env.now_us += 9000u;
    assert(mod_timer_tick(timer) == 0u);
    env.now_us += 32000u;
    assert(mod_timer_tick(timer) == 0u); /* replaces the event in the only slot */
    assert(mod_timer_tick(timer) == 10u);
    expect(2u, 5u, 4u);
    env.now_us += (uint64_t)INT32_MAX * 10000u;
    assert(mod_timer_tick(timer) == 0u);
    expect(3u, 5u, INT32_MAX);
    stop(5u);
    stop(5u);
    charged(0u);
}

int main(void)
{
    hl_init(&env, &drv_registry, "home", "home");
    env.cfg.event_queue_cap = 1u;
    hl_create(&env);
    assert(mod_timer_create(&env.cfg.sys, &timer) == CART_OK);
    cart_service_t svc = mod_timer_service(timer);
    svc.memory.max_app_bytes = MOD_TIMER_APP_BYTES;
    hl_register(&env, &svc, &svc_id);
    drv_begin(&env, CART_TIMER_SERVICE);
    hl_start(&env, "home");
    wire();
    deadlines();
    for (uint32_t i = 1u; i <= CART_TIMER_MAX_SLOTS; ++i) assert(set(i, 50u, 1u) == CART_OK);
    assert(set(1u, CART_TIMER_MAX_MS, 1u) == CART_OK);
    assert(set(99u, 1u, 1u) == CART_ERR_QUOTA);
    charged(MOD_TIMER_APP_BYTES);
    stop(0u);
    charged(0u);
    assert(set(1u, 1u, 1u) == CART_OK);
    drv_launch("b");
    assert(mod_timer_tick(timer) == UINT32_MAX);
    charged(0u);
    cart_host_shutdown(env.host);
    mod_timer_destroy(timer);
    hl_finish(&env);
    return 0;
}
