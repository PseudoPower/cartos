/* T15 test_headless_catalog_switch: one Launcher client, several products. */
#include "apps/app_launcher.h"
#include "apps/app_target.h"
#include "book_manifest.h"
#include "cart_catalog.h"
#include "cart_catalog_v1.h"
#include "hl_env.h"
#include "launcher_manifest.h"
#include "mod_catalog.h"
#include "plain_manifest.h"

#define APP_LAUNCHER {"launcher", launcher_name, &launcher_manifest, &app_launcher, false, NULL, NULL}
#define APP_BOOK     {"book", book_name, &book_manifest, &app_target, true, NULL, NULL}
#define APP_PLAIN    {"plain", plain_name, &plain_manifest, &app_target, true, NULL, NULL}

static const cart_static_app_t table_a[] = {APP_LAUNCHER, APP_BOOK, APP_PLAIN,
    {"renamed", "Wrong ID", &plain_manifest, &app_target, true, NULL, NULL}};
static const cart_static_app_t table_b[] = {APP_PLAIN, APP_LAUNCHER, APP_BOOK};
static const cart_registry_t reg_a = {table_a, 4u};
static const cart_registry_t reg_b = {table_b, 3u};

static hl_env_t       env;
static hl_probe_t     probe;
static cart_service_t catalog;
static cart_service_t reader;
static const char    *deny_app;

static cart_err_t reader_call(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                              const uint8_t *req, size_t req_len, uint8_t *resp, size_t *resp_io_len)
{
    (void)ctx; (void)host; (void)account; (void)op; (void)req; (void)req_len; (void)resp;
    (void)resp_io_len;
    return CART_OK;
}

static bool authorize(void *ctx, const char *app_id, const char *svc, uint16_t ver)
{
    (void)ctx; (void)ver;
    return !(deny_app && strcmp(app_id, deny_app) == 0 && strcmp(svc, "reader") == 0);
}

/* reader_version 0 leaves reader out. */
static void boot(const cart_registry_t *reg, uint16_t reader_version, const char *denied)
{
    deny_app = denied;
    hl_init(&env, reg, "launcher", "launcher");
    env.cfg.authorize_svc = authorize;
    hl_create(&env);
    hl_probe_init(&probe);
    hl_register(&env, &probe.svc, NULL);
    catalog = cart_mod_catalog_service(reg);
    hl_register(&env, &catalog, NULL);
    if (reader_version) {
        reader = (cart_service_t){.name = "reader", .version = reader_version, .call_sync = reader_call};
        hl_register(&env, &reader, NULL);
    }
    hl_start(&env, "launcher");
}

static cart_catalog_item_t item(uint32_t i)
{
    const hl_report_t *e = hl_probe_find(&probe, LAUNCHER_ITEM, i);
    assert(e && e->len == CART_CATALOG_ITEM_SIZE);
    cart_rd_t r = cart_rd_init(e->data, e->len);
    cart_catalog_item_t it;
    assert(cart_catalog_item_decode(&r, &it) && cart_rd_done(&r));
    return it;
}

static void launch(uint32_t index)
{
    probe.count = 0u;
    hl_post(&env, CART_EV_KEY, index, 0);
    (void)hl_settle(&env);
}

/* book is at `index`, blocked for `reason`; forcing it keeps the Launcher. */
static void expect_blocked(uint32_t index, cart_preflight_reason_t reason, uint32_t actual)
{
    cart_catalog_item_t it = item(index);
    assert(strcmp(it.id, "book") == 0 && strcmp(it.name, "微信读书") == 0);
    assert(it.reason == reason && strcmp(it.detail, "reader") == 0);
    assert(it.expected == 1u && it.actual == actual && it.grant_bytes == 0u && it.flags == 0u);

    const uint32_t gen = cart_host_app_gen(env.host);
    launch(index);
    assert(cart_host_app_gen(env.host) == gen && !hl_probe_find(&probe, LAUNCHER_PAUSED, 0u));
    assert(!hl_probe_find(&probe, TARGET_START, 0u) && hl_probe_count(&probe, LAUNCHER_FAILED) == 1u);
    cart_launch_fail_payload_t p;
    const hl_report_t *e = hl_probe_find(&probe, LAUNCHER_FAILED, 0u);
    assert(e->len == sizeof(p));
    memcpy(&p, e->data, sizeof(p));
    assert(strcmp(p.app_id, "book") == 0 && strcmp(p.detail_name, "reader") == 0);
    assert(p.expected == 1u && p.actual == actual);
}

static void test_list_and_switch(void)
{
    boot(&reg_a, 1u, NULL);
    assert(hl_probe_find(&probe, LAUNCHER_LISTED, 0u)->data[0] == 3u); /* hidden Launcher skipped */
    cart_catalog_item_t it = item(0u);
    assert(strcmp(it.id, "book") == 0 && it.reason == CART_PF_OK && it.optional_issues == 2u);
    assert(it.grant_bytes == 768u * KIB && it.flags == 0u);
    it = item(1u);
    assert(strcmp(it.id, "plain") == 0 && strcmp(it.name, "Notes") == 0);
    assert(it.reason == CART_PF_OK && it.optional_issues == 0u);
    assert(it.grant_bytes == 1u * MIB && it.flags == 0u); /* no stated preference, not degraded */
    it = item(2u);
    assert(strcmp(it.id, "renamed") == 0 && it.reason == CART_PF_MANIFEST_INVALID);

    const uint32_t gen = cart_host_app_gen(env.host);
    launch(0u);
    assert(hl_probe_count(&probe, LAUNCHER_PAUSED) == 1u && cart_host_app_gen(env.host) == gen + 1u);
    const hl_report_t *e = hl_probe_find(&probe, TARGET_START, 0u);
    assert(e && e->len == 8u + CART_LAUNCH_ARGS_MAX);
    cart_rd_t r = cart_rd_init(e->data, e->len);
    assert(cart_rd_u32(&r) == 768u * KIB && cart_rd_i32(&r) == CART_OK);

    launch(0u); /* KEY exits the target */
    assert(hl_probe_count(&probe, LAUNCHER_ITEM) == 3u); /* back in a fresh Launcher */
    hl_finish(&env);

    boot(&reg_b, 1u, NULL); /* edited table, same client */
    assert(strcmp(item(0u).id, "plain") == 0 && strcmp(item(1u).id, "book") == 0);
    assert(!hl_probe_find(&probe, LAUNCHER_ITEM, 2u));
    hl_finish(&env);
}

static void test_unavailable_reader(void)
{
    boot(&reg_a, 0u, NULL);
    expect_blocked(0u, CART_PF_SVC_MISSING, 0u);
    hl_finish(&env);

    boot(&reg_a, 2u, NULL);
    expect_blocked(0u, CART_PF_SVC_VER_MISMATCH, 2u);
    hl_finish(&env);

    boot(&reg_a, 1u, "book"); /* target denied */
    expect_blocked(0u, CART_PF_SVC_DENIED, 1u);
    hl_finish(&env);

    boot(&reg_a, 1u, "launcher"); /* the caller's own rights do not matter */
    assert(item(0u).reason == CART_PF_OK);
    launch(0u);
    assert(hl_probe_find(&probe, TARGET_START, 0u));
    hl_finish(&env);
}

static void test_degraded(void)
{
    deny_app = NULL;
    hl_init(&env, &reg_a, "launcher", "launcher");
    env.cfg.memory.max_app_host_bytes = 512u * KIB;
    hl_create(&env);
    hl_probe_init(&probe);
    hl_register(&env, &probe.svc, NULL);
    catalog = cart_mod_catalog_service(&reg_a);
    hl_register(&env, &catalog, NULL);
    reader = (cart_service_t){.name = "reader", .version = 1u, .call_sync = reader_call};
    hl_register(&env, &reader, NULL);
    hl_start(&env, "launcher");
    const cart_catalog_item_t it = item(0u);
    assert(it.reason == CART_PF_OK && it.grant_bytes == 512u * KIB);
    assert(it.flags == CART_CATALOG_ITEM_DEGRADED);
    hl_finish(&env);
}

static cart_err_t raw_list(uint32_t offset, uint16_t limit, size_t cap, uint8_t *buf, size_t *len)
{
    uint8_t req[CART_CATALOG_REQ_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_catalog_req_encode(&w, &(cart_catalog_req_t){offset, limit});
    *len = cap;
    return catalog.call_sync(catalog.ctx, env.host, (cart_mem_account_t){0}, CART_CATALOG_OP_LIST,
                             req, sizeof(req), buf, len);
}

static void expect_page(const uint8_t *buf, size_t len, uint32_t next, uint16_t count, uint16_t flags)
{
    cart_rd_t r = cart_rd_init(buf, len);
    cart_catalog_head_t h;
    assert(cart_catalog_head_decode(&r, &h));
    assert(h.next_offset == next && h.count == count && h.flags == flags);
    assert(len == CART_CATALOG_HEAD_SIZE + (size_t)count * CART_CATALOG_ITEM_SIZE);
}

static void test_paging_bounds(void)
{
    static uint8_t buf[CART_CATALOG_HEAD_SIZE + 4u * CART_CATALOG_ITEM_SIZE];
    size_t len;
    boot(&reg_a, 1u, NULL);
    assert(raw_list(0u, 10u, sizeof(buf), buf, &len) == CART_OK);
    expect_page(buf, len, 3u, 3u, CART_CATALOG_PAGE_END);
    assert(raw_list(0u, 2u, sizeof(buf), buf, &len) == CART_OK);
    expect_page(buf, len, 2u, 2u, 0u);
    assert(raw_list(2u, 1u, sizeof(buf), buf, &len) == CART_OK);
    expect_page(buf, len, 3u, 1u, CART_CATALOG_PAGE_END);

    const size_t one = CART_CATALOG_HEAD_SIZE + CART_CATALOG_ITEM_SIZE;
    memset(buf, 0xEE, sizeof(buf));
    assert(raw_list(0u, 10u, 2u * one - CART_CATALOG_HEAD_SIZE - 1u, buf, &len) == CART_OK);
    expect_page(buf, len, 1u, 1u, 0u); /* room for one and most of a second */
    assert(buf[one] == 0xEEu);
    memset(buf, 0xEE, sizeof(buf));
    assert(raw_list(0u, 10u, one - 1u, buf, &len) == CART_ERR_OVERFLOW);
    assert(len == one - 1u && buf[0] == 0xEEu); /* failure writes nothing */
    assert(raw_list(3u, 1u, CART_CATALOG_HEAD_SIZE, buf, &len) == CART_OK);
    expect_page(buf, len, 3u, 0u, CART_CATALOG_PAGE_END);
    assert(raw_list(UINT32_MAX, UINT16_MAX, sizeof(buf), buf, &len) == CART_OK);
    expect_page(buf, len, UINT32_MAX, 0u, CART_CATALOG_PAGE_END);
    assert(raw_list(3u, 1u, CART_CATALOG_HEAD_SIZE - 1u, buf, &len) == CART_ERR_OVERFLOW);
    assert(raw_list(0u, 0u, sizeof(buf), buf, &len) == CART_ERR_INVALID);

    static const uint8_t reserved[CART_CATALOG_REQ_SIZE] = {0, 0, 0, 0, 1, 0, 1, 0};
    len = sizeof(buf);
    const cart_mem_account_t acc = {0};
    assert(catalog.call_sync(catalog.ctx, env.host, acc, CART_CATALOG_OP_LIST, reserved,
                             sizeof(reserved), buf, &len) == CART_ERR_INVALID);
    assert(catalog.call_sync(catalog.ctx, env.host, acc, CART_CATALOG_OP_LIST, reserved, 7u, buf,
                             &len) == CART_ERR_INVALID);
    assert(catalog.call_sync(catalog.ctx, env.host, acc, 2u, reserved, 8u, buf, &len) ==
           CART_ERR_INVALID);
    hl_finish(&env);
}

static void test_golden(void)
{
    static const uint8_t req[] = {2, 0, 0, 0, 4, 0, 0, 0};
    static const uint8_t head[] = {3, 0, 0, 0, 1, 0, 1, 0};
    static const uint8_t tail[] = {
        1, 0, 0, 0, 2, 0, 0, 0, 0, 0, 8, 0, 0xF9, 0xFF, 0xFF, 0xFF, 8, 0, 3, 1
    };
    static uint8_t golden[CART_CATALOG_ITEM_SIZE]; /* static: keep test frames small */
    memcpy(golden, "ab", 2u);
    memcpy(golden + 32, "字", 3u);
    memcpy(golden + 80, "reader", 6u);
    memcpy(golden + 104, tail, sizeof(tail));

    static uint8_t buf[CART_CATALOG_ITEM_SIZE];
    cart_wr_t w = cart_wr_init(buf, sizeof(buf));
    cart_catalog_req_encode(&w, &(cart_catalog_req_t){2u, 4u});
    assert(w.len == sizeof(req) && memcmp(buf, req, sizeof(req)) == 0);
    w = cart_wr_init(buf, sizeof(buf));
    cart_catalog_head_encode(&w, &(cart_catalog_head_t){3u, 1u, CART_CATALOG_PAGE_END});
    assert(w.len == sizeof(head) && memcmp(buf, head, sizeof(head)) == 0);
    static const cart_catalog_item_t it = {
        .id = "ab", .name = "字", .detail = "reader", .expected = 1u, .actual = 2u,
        .grant_bytes = 512u * KIB, .io_err = CART_ERR_IO, .reason = CART_PF_SVC_VER_MISMATCH,
        .optional_issues = 3u, .flags = CART_CATALOG_ITEM_DEGRADED
    };
    w = cart_wr_init(buf, sizeof(buf));
    cart_catalog_item_encode(&w, &it);
    assert(!w.bad && w.len == sizeof(golden) && memcmp(buf, golden, sizeof(golden)) == 0);

    static cart_catalog_item_t back;
    for (size_t n = 0u; n <= sizeof(golden); ++n) {
        cart_rd_t r = cart_rd_init(golden, n);
        assert(cart_catalog_item_decode(&r, &back) == (n == sizeof(golden)));
    }
    assert(strcmp(back.name, "字") == 0 && back.io_err == CART_ERR_IO && back.reason == 8u);
    golden[sizeof(golden) - 1u] = 2u; /* unknown flag */
    cart_rd_t r = cart_rd_init(golden, sizeof(golden));
    assert(!cart_catalog_item_decode(&r, &back));

    static uint8_t bad_item[CART_CATALOG_ITEM_SIZE];
    memcpy(bad_item, golden, sizeof(bad_item));
    bad_item[sizeof(bad_item) - 1u] = 0u; /* valid flags */
    bad_item[0] = 0u; bad_item[1] = 0u;    /* empty id */
    r = cart_rd_init(bad_item, sizeof(bad_item));
    assert(!cart_catalog_item_decode(&r, &back));

    memcpy(bad_item, golden, sizeof(bad_item));
    bad_item[sizeof(bad_item) - 1u] = 0u;
    bad_item[32] = 0u; bad_item[33] = 0u; bad_item[34] = 0u; /* empty name */
    r = cart_rd_init(bad_item, sizeof(bad_item));
    assert(!cart_catalog_item_decode(&r, &back));

    memcpy(bad_item, golden, sizeof(bad_item));
    bad_item[sizeof(bad_item) - 1u] = 0u;
    bad_item[32] = 0xFFu; bad_item[33] = 0u; bad_item[34] = 0u; /* invalid UTF-8 name */
    r = cart_rd_init(bad_item, sizeof(bad_item));
    assert(!cart_catalog_item_decode(&r, &back));

    memcpy(bad_item, golden, sizeof(bad_item));
    bad_item[sizeof(bad_item) - 1u] = 0u;
    bad_item[120] = (uint8_t)(CART_PF_HOST_MEMORY_EXCEEDED + 1u); /* out-of-range reason */
    r = cart_rd_init(bad_item, sizeof(bad_item));
    assert(!cart_catalog_item_decode(&r, &back));
}

static uint32_t fake_next_offset;
static uint16_t fake_count;
static uint16_t fake_flags;

static cart_err_t fake_svc_call(cart_host_t *host, uint16_t svc_id, uint16_t op,
                                const uint8_t *req, size_t req_len,
                                uint8_t *resp, size_t *resp_io_len)
{
    (void)host; (void)svc_id; (void)op; (void)req; (void)req_len;
    cart_wr_t w = cart_wr_init(resp, *resp_io_len);
    cart_catalog_head_encode(&w, &(cart_catalog_head_t){fake_next_offset, fake_count, fake_flags});
    if (fake_count != 0u) {
        static const cart_catalog_item_t one = {.id = "x", .name = "X"};
        cart_catalog_item_encode(&w, &one);
    }
    assert(!w.bad);
    *resp_io_len = w.len;
    return CART_OK;
}

static void test_client_wraparound_and_guards(void)
{
    static uint8_t buf[CART_CATALOG_BUF(2u)];
    static cart_catalog_page_t page;
    const cart_service_t bad_svc = cart_mod_catalog_service(NULL);
    uint8_t req[CART_CATALOG_REQ_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_catalog_req_encode(&w, &(cart_catalog_req_t){0u, 1u});
    size_t len = sizeof(buf);
    assert(bad_svc.call_sync(bad_svc.ctx, NULL, (cart_mem_account_t){0}, CART_CATALOG_OP_LIST,
                             req, sizeof(req), buf, &len) == CART_ERR_INVALID);

    const cart_guest_ops_t ops = {.svc_call = fake_svc_call};
    const cart_guest_ctx_t prev = cart_guest_native_bind((cart_guest_ctx_t){NULL, &ops});

    assert(cart_catalog_fetch(1u, 0u, 1u, buf, sizeof(buf), NULL) == CART_ERR_INVALID);
    assert(cart_catalog_fetch(1u, 0u, 0u, buf, sizeof(buf), &page) == CART_ERR_INVALID);

    /* uint32_t wraparound: 0 - UINT32_MAX == 1 must still be rejected as CART_ERR_FAULT. */
    fake_next_offset = 0u;
    fake_count = 1u;
    fake_flags = 0u;
    assert(cart_catalog_fetch(1u, UINT32_MAX, 1u, buf, sizeof(buf), &page) == CART_ERR_FAULT);

    fake_next_offset = UINT32_MAX;
    fake_count = 0u;
    fake_flags = CART_CATALOG_PAGE_END;
    assert(cart_catalog_fetch(1u, UINT32_MAX, 1u, buf, sizeof(buf), &page) == CART_OK);
    assert(cart_catalog_last(&page));

    (void)cart_guest_native_bind(prev);
}

int main(void)
{
    test_golden();
    test_client_wraparound_and_guards();
    test_paging_bounds();
    test_list_and_switch();
    test_unavailable_reader();
    test_degraded();
    return 0;
}
