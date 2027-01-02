/* T22: presets, and one manifest judged alike by catalog, check and launch. */
#include "apps/app_launcher.h"
#include "apps/app_target.h"
#include "cart_catalog_v1.h"
#include "cart_profile.h"
#include "hl_env.h"
#include "launcher_manifest.h"
#include "mod_catalog.h"
#include "weread_sample_manifest.h"

static const cart_static_app_t table[] = {
    {"launcher", launcher_name, &launcher_manifest, &app_launcher, false, NULL, NULL},
    {"weread", weread_sample_name, &weread_sample_manifest, &app_target, true, NULL, NULL}
};
static const cart_registry_t reg = {table, 2u};

static hl_env_t           env;
static hl_probe_t         probe;
static cart_service_t     catalog;
static cart_service_t     storage[CART_PROFILE_MAX_SERVICES];
static cart_mem_ticket_t  held;

/* Every service double. op n reserves n * 512 KiB for the caller and keeps it. */
static cart_err_t stub_call(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                            const uint8_t *req, size_t req_len, uint8_t *resp, size_t *resp_io_len)
{
    (void)ctx; (void)req; (void)req_len; (void)resp; (void)resp_io_len;
    return cart_mem_reserve(cart_host_memory(host), account, (size_t)op * 512u * KIB, &held);
}

static size_t stubs_for(const cart_profile_t *p, cart_service_t *out)
{
    for (size_t i = 0u; i < p->count; ++i) {
        out[i] = (cart_service_t){
            .name = p->services[i].name, .version = p->services[i].version, .call_sync = stub_call
        };
    }
    return p->count;
}

static void boot(const cart_profile_t *p)
{
    static cart_service_t impls[CART_PROFILE_MAX_SERVICES];
    uint32_t missing = 1u;
    hl_init(&env, &reg, "launcher", "launcher");
    env.cfg.memory = p->memory;
    hl_create(&env);
    hl_probe_init(&probe);
    hl_register(&env, &probe.svc, NULL);
    catalog = cart_mod_catalog_service(&reg);
    hl_register(&env, &catalog, NULL);
    assert(cart_profile_assemble(env.host, p, impls, stubs_for(p, impls), storage,
                                 CART_PROFILE_MAX_SERVICES, &missing) == CART_OK);
    assert(missing == 0u);
    assert(cart_registry_check(env.host, &reg, "launcher", NULL, NULL, NULL, NULL) == CART_OK);
    hl_start(&env, "launcher");
}

static void launch(void)
{
    probe.count = 0u;
    hl_post(&env, CART_EV_KEY, 0u, 0);
    (void)hl_settle(&env);
}

static void target_key(uint32_t cmd)
{
    hl_post(&env, CART_EV_KEY, cmd, 0);
    (void)hl_settle(&env);
}

/* arg0 and the 64 argument bytes, as the target saw them. */
static uint32_t started_grant(void)
{
    const hl_report_t *e = hl_probe_find(&probe, TARGET_START, 0u);
    assert(e && e->len == 8u + CART_LAUNCH_ARGS_MAX);
    for (uint32_t i = 0u; i < CART_LAUNCH_ARGS_MAX; ++i) assert(e->data[8u + i] == i);
    cart_rd_t r = cart_rd_init(e->data, e->len);
    return cart_rd_u32(&r);
}

/* Catalog, check function and real launch agree on reason, numbers and grant. */
static void expect_verdict(const cart_profile_t *p, cart_preflight_reason_t reason,
                           uint32_t expected, uint32_t actual, uint32_t grant)
{
    boot(p);
    cart_preflight_diag_t diag;
    uint32_t checked = 1u;
    const cart_err_t err = cart_registry_check(env.host, &reg, "weread", &diag, NULL, NULL, &checked);
    assert((err == CART_OK) == (reason == CART_PF_OK) && checked == grant);
    assert(diag.reason == reason && diag.expected == expected && diag.actual == actual);

    const hl_report_t *e = hl_probe_find(&probe, LAUNCHER_ITEM, 0u);
    assert(e);
    cart_rd_t r = cart_rd_init(e->data, e->len);
    cart_catalog_item_t it;
    assert(cart_catalog_item_decode(&r, &it) && strcmp(it.id, "weread") == 0);
    assert(it.reason == reason && it.expected == expected && it.actual == actual);
    assert(it.grant_bytes == grant && it.flags == 0u);

    const uint32_t gen = cart_host_app_gen(env.host);
    launch();
    if (reason == CART_PF_OK) {
        assert(started_grant() == grant);
    } else {
        cart_launch_fail_payload_t f;
        e = hl_probe_find(&probe, LAUNCHER_FAILED, 0u);
        assert(e && e->len == sizeof(f));
        memcpy(&f, e->data, sizeof(f));
        assert(strcmp(f.app_id, "weread") == 0 && f.expected == expected && f.actual == actual);
        assert(strcmp(f.detail_name, diag.detail_name) == 0);
        assert(cart_host_app_gen(env.host) == gen && !hl_probe_find(&probe, LAUNCHER_PAUSED, 0u));
    }
    hl_finish(&env);
}

static void test_same_verdict_everywhere(void)
{
    const uint32_t min = 1536u * KIB;
    expect_verdict(&cart_profile_minimal, CART_PF_HOST_MEMORY_EXCEEDED, min, 0u, 0u);
    expect_verdict(&cart_profile_standard, CART_PF_HOST_MEMORY_EXCEEDED, min, 512u * KIB, 0u);
    expect_verdict(&cart_profile_audio, CART_PF_HOST_MEMORY_EXCEEDED, min, 1u * MIB, 0u);
    expect_verdict(&cart_profile_reader, CART_PF_OK, 0u, 0u, 3u * MIB);
    expect_verdict(&cart_profile_desktop, CART_PF_OK, 0u, 0u, 3u * MIB);
}

/* An earlier generation still holds quota when the same app starts again. */
static void test_draining_quota(void)
{
    boot(&cart_profile_reader); /* pool 4 MiB, one app 3 MiB, app minimum 1.5 MiB */
    launch();
    assert(started_grant() == 3u * MIB);
    target_key(4u); /* reader keeps 2 MiB */
    target_key(0u);
    cart_mem_stats_t st;
    assert(cart_mem_snapshot(cart_host_memory(env.host), &st) == CART_OK);
    assert(st.app_pool.reserved_bytes == 2u * MIB);
    const cart_mem_ticket_t first = held;

    launch(); /* fits, with what is left */
    assert(started_grant() == 2u * MIB);
    target_key(2u); /* 1 MiB more: 1 MiB left, below the minimum */
    target_key(0u);
    const cart_mem_ticket_t second = held;
    assert(second != first);

    launch(); /* static check passes, activation does not: recover to the Launcher */
    assert(hl_probe_count(&probe, LAUNCHER_PAUSED) == 1u);
    assert(!hl_probe_find(&probe, TARGET_START, 0u));
    assert(hl_probe_count(&probe, LAUNCHER_LISTED) == 1u);

    assert(cart_mem_release(cart_host_memory(env.host), first) == CART_OK);
    assert(cart_mem_release(cart_host_memory(env.host), second) == CART_OK);
    launch(); /* nothing remembers the failure */
    assert(started_grant() == 3u * MIB);
    hl_finish(&env);
}

static void test_presets(void)
{
    static const cart_profile_t *const all[] = {
        &cart_profile_minimal, &cart_profile_standard, &cart_profile_reader,
        &cart_profile_audio, &cart_profile_desktop, &cart_profile_player, &cart_profile_paper
    };
    static const uint8_t counts[] = {0u, 6u, 11u, 8u, 15u, 7u, 16u};
    for (size_t i = 0u; i < 7u; ++i) {
        const cart_profile_t *p = all[i];
        assert(p->count == counts[i]);
        assert(p->memory.max_app_host_bytes <= p->memory.app_pool_bytes);
        for (uint32_t s = 0u; s < p->count; ++s) {
            const cart_profile_service_t *v = &p->services[s];
            assert(strlen(v->name) < CART_SVC_NAME_MAX && v->memory.max_app_bytes > 0u);
            assert(v->required == (p == &cart_profile_player ? strcmp(v->name, "timer") != 0 && strcmp(v->name, "disk") != 0 &&
                                                                   strcmp(v->name, "power") != 0
                                                             : strcmp(v->name, "ui.tree") == 0));
            assert(!v->memory.allow_background || p->memory.background_pool_bytes > 0u);
            assert(!v->memory.allow_system || p->memory.system_pool_bytes > 0u);
            for (uint32_t o = 0u; o < s; ++o) assert(strcmp(p->services[o].name, v->name) != 0);
        }
    }
}

static void test_assembly_errors(void)
{
    static cart_service_t impls[CART_PROFILE_MAX_SERVICES];
    const cart_profile_t *p = &cart_profile_standard;
    uint32_t missing;
    uint16_t id;
    hl_init(&env, &reg, "launcher", "launcher");
    hl_create(&env);
    assert(stubs_for(p, impls) == 6u);

    /* ui.tree is services[0]; leaving it out fails and registers nothing. */
    assert(cart_profile_assemble(env.host, p, impls + 1, 2u, storage, 4u, &missing) ==
           CART_ERR_NOT_FOUND);
    assert(missing == 0x39u);
    assert(cart_bind_service(env.host, "fs", 1u, &id) == CART_ERR_NOT_FOUND);

    assert(cart_profile_assemble(env.host, p, impls, 4u, storage, 3u, &missing) == CART_ERR_OVERFLOW);
    impls[2] = impls[1];
    assert(cart_profile_assemble(env.host, p, impls, 3u, storage, 4u, NULL) == CART_ERR_INVALID);
    impls[2].name = "weread";
    assert(cart_profile_assemble(env.host, p, impls, 3u, storage, 4u, NULL) == CART_ERR_INVALID);
    impls[2].name = "kv";
    impls[2].version = 2u;
    assert(cart_profile_assemble(env.host, p, impls, 3u, storage, 4u, NULL) == CART_ERR_INVALID);
    assert(cart_bind_service(env.host, "ui.tree", 1u, &id) == CART_ERR_NOT_FOUND);

    /* Optional ones may be absent: reported, never replaced by a shell. */
    impls[0].memory.max_app_bytes = 7u;
    assert(cart_profile_assemble(env.host, p, impls, 1u, storage, 1u, &missing) == CART_OK);
    assert(missing == 0x3Eu && storage[0].memory.max_app_bytes == 512u * KIB);
    assert(cart_bind_service(env.host, "ui.tree", 1u, &id) == CART_OK);
    assert(cart_bind_service(env.host, "kv", 1u, &id) == CART_ERR_NOT_FOUND);
    hl_finish(&env);
}

static void test_malformed_profiles(void)
{
    static cart_profile_service_t svcs[2];
    static cart_profile_t bad_p;
    static const cart_service_t ui_impl = {.name = "ui.tree", .version = 1u, .call_sync = stub_call};
    uint32_t missing = 7u;
    uint16_t id = 0u;

    hl_init(&env, &reg, "launcher", "launcher");
    hl_create(&env);

    assert(cart_profile_assemble(env.host, NULL, &ui_impl, 1u, storage, 2u, &missing) ==
           CART_ERR_INVALID);
    bad_p = (cart_profile_t){.name = NULL, .count = 0u, .services = NULL};
    assert(cart_profile_assemble(env.host, &bad_p, NULL, 0u, storage, 2u, &missing) ==
           CART_ERR_INVALID);
    bad_p = (cart_profile_t){.name = "", .count = 0u, .services = NULL};
    assert(cart_profile_assemble(env.host, &bad_p, NULL, 0u, storage, 2u, &missing) ==
           CART_ERR_INVALID);
    bad_p = (cart_profile_t){.name = "bad", .count = 1u, .services = NULL};
    assert(cart_profile_assemble(env.host, &bad_p, &ui_impl, 1u, storage, 2u, &missing) ==
           CART_ERR_INVALID);

    bad_p.services = svcs;
    svcs[0] = (cart_profile_service_t){.name = NULL, .version = 1u, .required = true};
    assert(cart_profile_assemble(env.host, &bad_p, &ui_impl, 1u, storage, 2u, &missing) ==
           CART_ERR_INVALID);
    svcs[0].name = "";
    assert(cart_profile_assemble(env.host, &bad_p, &ui_impl, 1u, storage, 2u, &missing) ==
           CART_ERR_INVALID);
    svcs[0].name = "012345678901234567890123"; /* 24 bytes: no room for NUL */
    assert(cart_profile_assemble(env.host, &bad_p, &ui_impl, 1u, storage, 2u, &missing) ==
           CART_ERR_INVALID);
    svcs[0] = (cart_profile_service_t){.name = "ui.tree", .version = 0u, .required = true};
    assert(cart_profile_assemble(env.host, &bad_p, &ui_impl, 1u, storage, 2u, &missing) ==
           CART_ERR_INVALID);

    bad_p.count = 2u;
    svcs[0] = (cart_profile_service_t){.name = "ui.tree", .version = 1u, .required = true};
    svcs[1] = svcs[0]; /* duplicate (name, version) */
    assert(cart_profile_assemble(env.host, &bad_p, &ui_impl, 1u, storage, 2u, &missing) ==
           CART_ERR_INVALID);
    assert(cart_bind_service(env.host, "ui.tree", 1u, &id) == CART_ERR_NOT_FOUND);
    hl_finish(&env);
}

int main(void)
{
    test_presets();
    test_assembly_errors();
    test_malformed_profiles();
    test_same_verdict_everywhere();
    test_draining_quota();
    return 0;
}
