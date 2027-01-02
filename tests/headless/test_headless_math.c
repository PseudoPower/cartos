/* Arithmetic the processor does not have gives the same results in a .cart. The
 * comparison is between the traces of both builds. */
#include "apps/app_math.h"
#include "hl_env.h"

static const cart_manifest_t m_math = {.id = "math", .abi_ver = 1u, .arch = CART_ARCH_NATIVE,
    .ram_bytes = 1024u, .req_count = 1u, .requires_svc = {{"probe", 1u}}};
static const cart_static_app_t apps[] = {{"math", "Math", &m_math, &app_math, true, NULL, NULL}};
static const cart_registry_t reg = {apps, 1u};

static hl_env_t   env;
static hl_probe_t probe;

int main(void)
{
    hl_init(&env, &reg, "math", "math");
    hl_create(&env);
    hl_probe_init(&probe);
    hl_register(&env, &probe.svc, NULL);
    hl_start(&env, "math");
    static const struct { uint32_t a; int32_t b; } in[] = {
        {0u, 0}, {1u, -1}, {1000u, 7}, {123456789u, -98765}, {2000000000u, 1000000}, {3u, 1000000000}
    };
    for (uint32_t i = 0u; i < 6u; ++i) {
        hl_post(&env, CART_EV_KEY, in[i].a, in[i].b);
        (void)hl_settle(&env);
        assert(hl_probe_count(&probe, MATH_RESULT) == i + 1u);
    }
    hl_finish(&env);
    return 0;
}
