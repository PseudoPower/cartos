/* Runner, registry and loader against the real Core, native and as .cart. */
#include "apps/app_script.h"
#include "cart_abi_wire.h"
#include "hl_env.h"

static const cart_manifest_t m_home = {.id = "home", .abi_ver = 1u, .arch = CART_ARCH_NATIVE,
    .ram_bytes = 1024u, .req_count = 1u, .requires_svc = {{"probe", 1u}}};
static const cart_manifest_t m_b = {.id = "b", .abi_ver = 1u, .arch = CART_ARCH_NATIVE,
    .ram_bytes = 1024u, .req_count = 1u, .requires_svc = {{"probe", 1u}}};
static const cart_manifest_t m_fb = {.id = "fallback", .abi_ver = 1u, .arch = CART_ARCH_NATIVE,
    .ram_bytes = 1024u, .req_count = 1u, .requires_svc = {{"probe", 1u}}};

static const cart_static_app_t apps[] = {
    {"home", "Home", &m_home, &app_script, true, NULL, NULL},
    {"b", "B", &m_b, &app_script, true, NULL, NULL},
    {"fallback", "Recovery", &m_fb, &app_script, false, NULL, NULL}
};
static const cart_registry_t reg = {apps, 3u};

static hl_env_t   env;
static hl_probe_t probe;

static void boot(void)
{
    hl_init(&env, &reg, "home", "fallback");
    hl_create(&env);
    hl_probe_init(&probe);
    hl_register(&env, &probe.svc, NULL);
    hl_start(&env, "home");
#if !HL_CART
    assert(env.runner.entry == &app_script);
#endif
}

static void key(uint32_t cmd)
{
    hl_post(&env, CART_EV_KEY, cmd, 0);
    (void)hl_settle(&env);
}

static const char *foreground(void) { return hl_foreground(&env); }

static void test_results_and_state(void)
{
    boot();
    assert(strcmp(foreground(), "home") == 0);
    assert(probe.count == 1u && probe.log[0].op == CART_EV_APP_START && probe.log[0].data[1] == 1u);

    probe.count = 0u;
    key(SCRIPT_MORE_TWICE); /* KEY, then two NULL resumes */
    assert(probe.count == 3u && probe.log[0].op == CART_EV_KEY);
    assert(probe.log[1].op == 0u && probe.log[2].op == 0u && probe.log[2].data[0] == 4u);

    probe.count = 0u;
    key(SCRIPT_LAUNCH_UNKNOWN); /* refused synchronously, app stays */
    assert(strcmp(foreground(), "home") == 0 && probe.count == 1u);

    key(SCRIPT_LAUNCH_B);
    assert(strcmp(foreground(), "b") == 0);
    key(SCRIPT_EXIT);
    assert(strcmp(foreground(), "home") == 0);
    const hl_report_t *last = &probe.log[probe.count - 1u]; /* same code, fresh state */
    assert(last->op == CART_EV_APP_START && last->data[0] == 1u && last->data[1] == 1u);

    key(SCRIPT_LAUNCH_B);
    key(SCRIPT_FAIL);
    assert(strcmp(foreground(), "fallback") == 0);
    hl_finish(&env);

    boot();
    key(SCRIPT_BAD_RESULT); /* unknown result is a fault */
    assert(strcmp(foreground(), "fallback") == 0);
    hl_finish(&env);
}

static void test_state_alloc_failure_falls_back(void)
{
    boot();
    hl_post(&env, CART_EV_KEY, SCRIPT_LAUNCH_B, 0);
    env.pass_allocs = HL_ALLOCS_BEFORE_STATE;
    env.fail_allocs = 1u; /* b's state */
    (void)hl_settle(&env);
    assert(env.fail_allocs == 0u && strcmp(foreground(), "fallback") == 0);
    hl_finish(&env);
}

static void test_hundred_switches(void)
{
    boot();
    const size_t bytes = env.live_bytes;
    const uint32_t allocs = env.live_allocs;
    for (uint32_t i = 0u; i < 50u; ++i) {
        probe.count = 0u;
        key(SCRIPT_LAUNCH_B);
        key(SCRIPT_EXIT);
        assert(strcmp(foreground(), "home") == 0);
        assert(env.live_bytes == bytes && env.live_allocs == allocs);
    }
    hl_finish(&env);
}

static struct { uint32_t calls; int level; size_t len; bool whole; } logged;

static void on_log(void *ctx, const char *app_id, int level, const char *msg, size_t len)
{
    assert(ctx == &logged && strcmp(app_id, "home") == 0);
    ++logged.calls;
    logged.level = level;
    logged.len = len;
    logged.whole = cart_utf8_valid((const uint8_t *)msg, len);
}

static void test_log(void)
{
    hl_init(&env, &reg, "home", "fallback");
    env.cfg.log_fn = on_log;
    env.cfg.log_ctx = &logged;
    hl_create(&env);
    hl_probe_init(&probe);
    hl_register(&env, &probe.svc, NULL);
    hl_start(&env, "home");
    key(SCRIPT_LOG);
    assert(logged.calls == 2u && logged.level == CART_LOG_INFO);
    assert(logged.len == 255u && logged.whole); /* cut between characters */
    hl_finish(&env);
}

/* A broken pointer is the one thing the two kinds treat differently. */
static void test_log_bad_pointer(void)
{
    hl_trace_enabled = false;
    boot();
    key(SCRIPT_LOG_BAD_POINTER);
#if HL_CART
    assert(strcmp(foreground(), "fallback") == 0 && env.vm.fault.what == NULL); /* reset by load */
#else
    assert(strcmp(foreground(), "home") == 0); /* Core ignored the call */
#endif
    hl_finish(&env);
    hl_trace_enabled = true;
}

#if !HL_CART
static void test_guest_calls_outside_step(void)
{
    uint16_t id = 7u;
    uint32_t req = 7u;
    size_t len = 0u;
    assert(cart_svc_bind("probe", 1u, &id) == CART_ERR_STALE && id == 7u);
    assert(cart_svc_call(1u, 1u, NULL, 0u, NULL, &len) == CART_ERR_STALE);
    assert(cart_svc_start(1u, 1u, NULL, 0u, &req) == CART_ERR_STALE && req == 7u);
    assert(cart_handle_drop(1u) == CART_ERR_STALE);
    assert(cart_blob_read(1u, 0u, NULL, &len, NULL) == CART_ERR_STALE);
    assert(cart_launch_app("b", NULL, 0u) == CART_ERR_STALE);
    cart_log_msg(0, "x", 1u);
}

static void test_runner_rejects_bad_images(void)
{
    static const cart_app_entry_t no_code = {4u, NULL};
    const uint8_t *good = (const uint8_t *)(const void *)&app_script;
    hl_init(&env, &reg, "home", "fallback");
    const cart_runner_t r = env.cfg.runners[CART_ARCH_NATIVE];
    assert(r.load(r.ctx, NULL, sizeof(app_script)) == CART_ERR_INVALID);
    assert(r.load(r.ctx, good, sizeof(app_script) - 1u) == CART_ERR_INVALID);
    assert(r.load(r.ctx, (const uint8_t *)(const void *)&no_code, sizeof(no_code)) == CART_ERR_INVALID);
    /* A perfect copy of a trusted entry is still not the trusted entry. */
    const cart_app_entry_t forged = app_script;
    assert(r.load(r.ctx, (const uint8_t *)(const void *)&forged, sizeof(forged)) == CART_ERR_INVALID);
    assert(env.live_allocs == 0u);
    assert(r.step(r.ctx, NULL, NULL, NULL, 1u, 0u) == CART_STEP_FAULT);
    assert(r.load(r.ctx, good, sizeof(app_script)) == CART_OK);
    assert(r.load(r.ctx, good, sizeof(app_script)) == CART_ERR_BUSY);
    r.unload(r.ctx);
    assert(env.live_allocs == 0u);
}

static void test_registry_rules(void)
{
    static const char id32[] = "0123456789012345678901234567890"; /* 31 + NUL fits */
    static const char id33[] = "01234567890123456789012345678901";
    static const char name49[] = "0123456789012345678901234567890123456789012345678";
    static const cart_manifest_t tiny = {.id = "x", .arch = CART_ARCH_NATIVE, .ram_bytes = 8u};
    static const cart_manifest_t rv32 = {.id = "b", .arch = CART_ARCH_RV32IM, .ram_bytes = 1024u};
    cart_static_app_t t[2] = {apps[0], apps[1]};
    const cart_registry_t r = {t, 2u};
    const cart_static_app_t *bad = NULL;

    assert(cart_registry_validate(&r, "home", "b", &bad) == CART_OK && !bad);
    assert(cart_registry_validate(&r, "nope", "b", &bad) == CART_ERR_NOT_FOUND && !bad);
    assert(cart_registry_validate(&r, "home", "nope", &bad) == CART_ERR_NOT_FOUND);
    assert(cart_registry_validate(&(cart_registry_t){t, 0u}, NULL, NULL, &bad) == CART_ERR_INVALID);
#define BAD(field, value)                                                          \
    do {                                                                           \
        t[1] = apps[1];                                                            \
        t[1].field = (value);                                                      \
        assert(cart_registry_validate(&r, NULL, NULL, &bad) == CART_ERR_INVALID);  \
        assert(bad == &t[1]);                                                      \
    } while (0)
    BAD(id, "home");
    BAD(id, "");
    BAD(id, NULL);
    BAD(id, id33);
    BAD(id, "bad\xFF");
    BAD(name, name49);
    BAD(name, "bad\xFF");
    BAD(name, NULL);
    BAD(manifest, NULL);
    BAD(manifest, &tiny); /* state larger than declared RAM */
    BAD(manifest, &rv32); /* native entry would reach the VM */
    BAD(entry, NULL);
#undef BAD
    t[1] = apps[1];
    t[1].id = id32; /* mismatching manifest ID is left to preflight */
    assert(cart_registry_validate(&r, NULL, NULL, &bad) == CART_OK);
}

#endif /* !HL_CART */

int main(void)
{
    test_results_and_state();
    test_state_alloc_failure_falls_back();
    test_hundred_switches();
    test_log();
    test_log_bad_pointer();
#if !HL_CART
    test_guest_calls_outside_step();
    test_runner_rejects_bad_images();
    test_registry_rules();
#endif
    return 0;
}
