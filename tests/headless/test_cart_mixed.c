/* Built with HL_CART only. A native Launcher next to .cart files: whatever an
 * application does, the Launcher comes back in time and the host stays intact. */
#include "apps/app_rogue.h"
#include "apps/app_script.h"
#include "hl_env.h"
#include "mod_catalog.h"
#include "cart_catalog_v1.h"

static const cart_manifest_t m_home = {.id = "home", .abi_ver = 1u, .arch = CART_ARCH_NATIVE,
    .ram_bytes = 1024u, .req_count = 1u, .requires_svc = {{"probe", 1u}}};
static const cart_static_app_t apps[] = {{"home", "Home", &m_home, &app_script, true, NULL, NULL}};
static const cart_registry_t reg = {apps, 1u};

static hl_env_t           env;
static hl_probe_t         probe;
static cart_loader_pair_t pair;

static void boot(void)
{
    hl_init(&env, &reg, "home", "home");
    const cart_app_loader_t built_in = cart_static_loader_interface(&env.loader);
    cart_loader_pair_init(&pair, &built_in, &env.cfg.loader);
    env.cfg.loader = cart_loader_pair_interface(&pair);
    hl_create(&env);
    hl_probe_init(&probe);
    hl_register(&env, &probe.svc, NULL);
    hl_start(&env, "home");
    assert(strcmp(hl_foreground(&env), "home") == 0);
    assert(env.runner.entry == &app_script); /* home.cart exists too; the built-in one wins */
}

static void launch(const char *id)
{
    assert(cart_host_request_switch(env.host, id, NULL, 0u) == CART_OK);
    (void)hl_settle(&env);
    assert(strcmp(hl_foreground(&env), id) == 0 && !env.runner.entry && env.vm.vm.rw);
}

static void test_rogue(uint32_t key, uint32_t limit_ms)
{
    boot();
    launch("rogue");
    const uint32_t gen = cart_host_app_gen(env.host);
    const uint64_t start = env.now_us;
    probe.count = 0u;
    hl_post(&env, CART_EV_KEY, key, 0);
    while (cart_host_app_gen(env.host) == gen || strcmp(hl_foreground(&env), "home") != 0) {
        (void)cart_host_pump(env.host, 2000u, 4000u);
        env.now_us += 1000u;
        assert(env.now_us - start <= limit_ms * 1000u);
    }
    (void)hl_settle(&env);
    assert(hl_probe_count(&probe, CART_EV_APP_START) == 1u && env.runner.entry == &app_script);
    launch("rogue"); /* the same file again, fresh */
    hl_finish(&env);
}

static void test_switching(void)
{
    boot();
    const size_t bytes = env.live_bytes;
    for (uint32_t i = 0u; i < 50u; ++i) {
        probe.count = 0u;
        hl_post(&env, CART_EV_KEY, SCRIPT_LAUNCH_B, 0); /* native asks for b.cart */
        (void)hl_settle(&env);
        assert(strcmp(hl_foreground(&env), "b") == 0);
        hl_post(&env, CART_EV_KEY, SCRIPT_EXIT, 0);
        (void)hl_settle(&env);
        assert(strcmp(hl_foreground(&env), "home") == 0 && env.live_bytes == bytes);
    }
    hl_finish(&env);
}

/* Each allocation on the way to a running .cart fails once. */
static void test_allocation_failures(void)
{
    for (uint32_t i = 0u; i < 3u; ++i) {
        boot();
        env.pass_allocs = i;
        env.fail_allocs = 1u;
        assert(cart_host_request_switch(env.host, "b", NULL, 0u) == CART_OK);
        (void)hl_settle(&env);
        assert(env.fail_allocs == 0u && strcmp(hl_foreground(&env), "home") == 0);
        /* Before the switch home stays, after it home starts anew. */
        assert(hl_probe_count(&probe, CART_EV_APP_START) == (i == 0u ? 1u : 2u));
        launch("b");
        hl_finish(&env);
    }
}

static void test_globals(void)
{
    boot();
    for (uint32_t i = 0u; i < 2u; ++i) { /* the second launch starts over */
        probe.count = 0u;
        launch("data");
        hl_post(&env, CART_EV_KEY, 1u, 0);
        (void)hl_settle(&env);
        const hl_report_t *first = hl_probe_find(&probe, CART_EV_APP_START, 0u);
        const hl_report_t *second = hl_probe_find(&probe, CART_EV_KEY, 0u);
        assert(first && first->len == 12u && memcmp(first->data, "abcdef\0\x11\0\0\0", 12u) == 0);
        assert(second && memcmp(second->data, "bbcdef\0\x22\xFF\xFF\xFF\xFF", 12u) == 0);
    }
    hl_finish(&env);
}

static void test_source(void)
{
    static cart_ext_app_t ext[3];
    static cart_source_t src;
    boot();
    cart_source_init(&src, &reg, ext, 3u);
    assert(cart_source_add_file(&src, &env.carts, "home.cart", true) == CART_ERR_BUSY);
    assert(cart_source_add_file(&src, &env.carts, "b.cart", true) == CART_OK);
    assert(cart_source_add_file(&src, &env.carts, "b.cart", true) == CART_ERR_BUSY);
    assert(env.open_files == 0u && src.count == 1u && ext[0].manifest.image_bytes != 0u);
    cart_location_t at;
    assert(cart_source_find_location(&src, "../b", &at) == CART_ERR_NOT_FOUND);
    assert(cart_source_find_location(&src, "b", &at) == CART_OK && strcmp(at.uri, "b.cart") == 0);
    cart_preflight_diag_t diag;
    assert(cart_source_check(env.host, &src, "bad", &diag, NULL, NULL, NULL) == CART_ERR_NOT_FOUND);
    assert(diag.reason == CART_PF_LOAD_ERROR);
    uint32_t grant;
    assert(cart_source_check(env.host, &src, "b", &diag, NULL, NULL, &grant) == CART_OK);
    static uint8_t resp[CART_CATALOG_HEAD_SIZE + CART_CATALOG_ITEM_SIZE];
    const uint8_t req[] = {1,0,0,0, 1,0,0,0};
    size_t len = sizeof(resp);
    const cart_service_t svc = cart_mod_catalog_source_service(&src);
    assert(svc.call_sync(svc.ctx, env.host, (cart_mem_account_t){0}, CART_CATALOG_OP_LIST,
                         req, sizeof(req), resp, &len) == CART_OK);
    cart_rd_t r = cart_rd_init(resp, len);
    cart_catalog_head_t h;
    cart_catalog_item_t it;
    assert(cart_catalog_head_decode(&r, &h) && h.count == 1u && h.next_offset == 2u);
    assert(cart_catalog_item_decode(&r, &it) && cart_rd_done(&r) && strcmp(it.id, "b") == 0);
    assert(it.reason == CART_PF_OK && it.grant_bytes == grant);
    hl_finish(&env);
}

static cart_err_t fake_scan_ok(void *ctx, const char *uri, size_t len,
                               bool (*each)(void *to, const char *name, bool is_dir), void *to)
{
    const char *const *entries = (const char *const *)ctx;
    assert(len == 0u && uri[0] == '\0');
    for (size_t i = 0u; entries[i]; ++i) {
        const char *s = entries[i];
        const size_t n = strlen(s);
        const bool is_dir = n != 0u && s[n - 1u] == '/';
        if (is_dir) {
            char dir_name[64];
            assert(n - 1u < sizeof(dir_name));
            memcpy(dir_name, s, n - 1u);
            dir_name[n - 1u] = '\0';
            if (!each(to, dir_name, true)) break;
        } else {
            if (!each(to, s, false)) break;
        }
    }
    return CART_OK;
}

static cart_err_t fake_scan_err(void *ctx, const char *uri, size_t len,
                                bool (*each)(void *to, const char *name, bool is_dir), void *to)
{
    (void)ctx;
    (void)uri;
    (void)len;
    (void)each;
    (void)to;
    return CART_ERR_NOT_FOUND;
}

static void test_add_dir(void)
{
    static cart_ext_app_t ext[6];
    static cart_source_t src;
    boot();
    cart_source_init(&src, &reg, ext, 6u);
    const cart_dir_api_t missing = {NULL, fake_scan_err};
    assert(cart_source_add_dir(NULL, &env.carts, &missing, "", true) == CART_ERR_INVALID);
    assert(cart_source_add_dir(&src, &env.carts, NULL, "", true) == CART_ERR_INVALID);
    assert(cart_source_add_dir(&src, &env.carts, &missing, "", true) == CART_ERR_NOT_FOUND);
    assert(src.count == 0u);

    env.fail_allocs = 1u;
    assert(cart_source_add_dir(&src, &env.carts, &missing, "", true) == CART_ERR_NOMEM);
    env.fail_allocs = 0u;

    /* Unsorted, with hidden files, directories, wrong extensions, case-insensitive
     * .CART, missing files, and built-in collisions. */
    static const char *const entries[] = {
        "rogue.cart", ".hidden.cart", "sub.cart/", "readme.txt", ".cart",
        "NOPE.CART", "home.cart", "b.cart", NULL
    };
    const cart_dir_api_t dirs = {(void *)(uintptr_t)entries, fake_scan_ok};
    assert(cart_source_add_dir(&src, &env.carts, &dirs, "", true) == CART_OK);
    assert(src.count == 2u);
    assert(strcmp(ext[0].manifest.id, "b") == 0 && strcmp(ext[0].uri, "b.cart") == 0 && ext[0].listed);
    assert(strcmp(ext[1].manifest.id, "rogue") == 0 && strcmp(ext[1].uri, "rogue.cart") == 0 && ext[1].listed);

    /* Capacity saturation stops cleanly at src->cap. */
    cart_source_init(&src, &reg, ext, 1u);
    static const char *const two[] = {"rogue.cart", "b.cart", NULL};
    const cart_dir_api_t two_dirs = {(void *)(uintptr_t)two, fake_scan_ok};
    assert(cart_source_add_dir(&src, &env.carts, &two_dirs, "", false) == CART_OK);
    assert(src.count == 1u && !ext[0].listed);
    assert(cart_source_add_dir(&src, &env.carts, &two_dirs, "", false) == CART_ERR_QUOTA);
    hl_finish(&env);
}

int main(void)
{
    test_source();
    test_add_dir();
    test_globals();
    test_switching();
    test_allocation_failures();
    for (uint32_t key = ROGUE_LOOP; key <= ROGUE_LAST; ++key) test_rogue(key, 400u);
    return 0;
}
