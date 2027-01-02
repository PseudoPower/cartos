/* state_bytes 0: both builds must pass NULL, including the MORE resume. */
#include "apps/app_zero.h"
#include "hl_env.h"

static const cart_manifest_t m_zero = {.id = "zero", .abi_ver = 1u, .arch = CART_ARCH_NATIVE,
    .ram_bytes = 1024u, .req_count = 1u, .requires_svc = {{"probe", 1u}}};
static const cart_static_app_t apps[] = {{"zero", "Zero", &m_zero, &app_zero, true, NULL, NULL}};
static const cart_registry_t reg = {apps, 1u};

static hl_env_t   env;
static hl_probe_t probe;

static void expect_null(uint16_t op, uint32_t nth)
{
    const hl_report_t *r = hl_probe_find(&probe, op, nth);
    assert(r && r->len == 1u && r->data[0] == 0u);
}

int main(void)
{
    hl_init(&env, &reg, "zero", "zero");
    hl_create(&env);
    hl_probe_init(&probe);
    hl_register(&env, &probe.svc, NULL);
    hl_start(&env, "zero");
    expect_null(CART_EV_APP_START, 0u);

    hl_post(&env, CART_EV_KEY, 0, 0);
    (void)hl_settle(&env);
    expect_null(CART_EV_KEY, 0u);

    hl_post(&env, CART_EV_KEY, ZERO_MORE, 0);
    (void)hl_settle(&env);
    expect_null(CART_EV_KEY, 1u);
    expect_null(0u, 0u); /* resumed with ev == NULL */

    hl_finish(&env);
    return 0;
}
