#include "cart_profile.h"
#include "mod_timer.h"
#include "starsand_manifest.h"
#include "stub_ui.h"

extern const cart_app_entry_t app_starsand;
static const cart_static_app_t apps[] = {{"starsand", starsand_name, &starsand_manifest, &app_starsand, true, NULL, NULL}};
static const cart_registry_t registry = {apps, 1u};
static hl_env_t env;
static stub_ui_t ui;
static cart_service_t services[2];
static uint64_t now;

static uint64_t clock_us(void *ctx) { (void)ctx; return now; }

static uint32_t picture(void)
{
    for (uint32_t i = 0u; i < ui.tree.count; ++i) {
        const cart_surface_desc_t *s = ui.tree.node[i].surface;
        if (!s) continue;
        assert(cart_surface_valid(s) && s->fmt == CART_PIX_I4);
        uint32_t hash = 0u;
        for (size_t k = 0; k < s->pixel_bytes; ++k) hash = 31u * hash + s->pixels[k];
        return hash;
    }
    assert(false);
    return 0u;
}

static void key(uint32_t k)
{
    hl_post(&env, CART_EV_KEY, k, 0);
    (void)hl_settle(&env);
}

int main(void)
{
    hl_init(&env, &registry, "starsand", "starsand");
    env.cfg.memory = cart_profile_standard.memory;
    hl_create(&env);
    stub_ui_init(&ui, &env.cfg.sys);
    ui.metrics.width = 320u;
    ui.metrics.height = 240u;
    cart_sys_hal_t sys = env.cfg.sys;
    sys.now_us = clock_us; /* independent of how many interpreter slices we need */
    mod_timer_t *timer;
    assert(mod_timer_create(&sys, &timer) == CART_OK);
    const cart_service_t impls[] = {ui.svc, mod_timer_service(timer)};
    assert(cart_profile_assemble(env.host, &cart_profile_standard, impls, 2u, services, 2u, NULL) == CART_OK);
    hl_start(&env, "starsand");
    const uint32_t first = picture();
    key(CART_KEY_LEFT);
    assert(picture() != first);
    key(CART_KEY_RIGHT);
    assert(picture() == first);
    now += 700000u;
    assert(mod_timer_tick(timer) == 0u);
    (void)hl_settle(&env);
    assert(picture() != first);
    key(CART_KEY_MENU);
    assert(mod_timer_tick(timer) == UINT32_MAX);
    key(CART_KEY_MENU);
    key(CART_KEY_UP);
    key(CART_KEY_DOWN);
    key(CART_KEY_SELECT);
    assert(mod_timer_tick(timer) == 700u && ui.commits == 10u);
    cart_host_shutdown(env.host);
    assert(mod_timer_tick(timer) == UINT32_MAX && ui.tree.count == 0u);
    mod_timer_destroy(timer);
    hl_finish(&env);
    return 0;
}
