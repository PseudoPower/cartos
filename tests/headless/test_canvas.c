/* T16 test_canvas_raw_rows_and_lifetime (M2 part) and ui.tree batch rules. */
#include "apps/app_script.h"
#include "pixel_fixture.h"
#include "stub_reader.h"
#include "stub_ui.h"

static const cart_manifest_t m_home = {.id = "home", .abi_ver = 1u, .arch = CART_ARCH_NATIVE,
    .ram_bytes = 1024u, .req_count = 1u, .requires_svc = {{"probe", 1u}}};
static const cart_manifest_t m_b = {.id = "b", .abi_ver = 1u, .arch = CART_ARCH_NATIVE,
    .ram_bytes = 1024u, .req_count = 1u, .requires_svc = {{"probe", 1u}}};
static const cart_static_app_t apps[] = {
    {"home", "Home", &m_home, &app_script, true, NULL, NULL}, {"b", "B", &m_b, &app_script, true, NULL, NULL}
};
static const cart_registry_t reg = {apps, 2u};

static hl_env_t      env;
static hl_probe_t    probe;
static stub_ui_t     ui;
static stub_reader_t reader;
static uint16_t      ui_id, reader_id;
static uint8_t       buf[512];
static cart_wr_t     w;

static void boot(void)
{
    hl_init(&env, &reg, "home", "home");
    hl_create(&env);
    hl_probe_init(&probe);
    hl_register(&env, &probe.svc, NULL);
    stub_ui_init(&ui, &env.cfg.sys);
    hl_register(&env, &ui.svc, &ui_id);
    stub_reader_init(&reader, &env, 1u);
    hl_register(&env, &reader.svc, &reader_id);
    hl_start(&env, "home");
}

static void finish(void)
{
    hl_finish(&env);
    stub_reader_deinit(&reader);
}

static void begin(void) { w = cart_wr_init(buf, sizeof(buf)); }

static cart_err_t send(void)
{
    cart_ui_put_commit(&w, CART_REFRESH_AUTO);
    assert(!w.bad);
    const cart_mem_account_t account = {cart_host_app_gen(env.host), ui_id, CART_MEM_APP};
    return ui.svc.call_sync(ui.svc.ctx, env.host, account, CART_UI_OP_APPLY_BATCH, buf, w.len, NULL, NULL);
}

/* Screen 1 > Canvas 2 */
static void canvas_tree(void)
{
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_CANVAS, 1u);
    assert(send() == CART_OK);
}

static cart_handle_t new_page(cart_pixel_fmt_t fmt, const cart_surface_desc_t **out)
{
    cart_mem_ticket_t t;
    const cart_mem_account_t account = {cart_host_app_gen(env.host), reader_id, CART_MEM_APP};
    const size_t bytes = stub_reader_page_bytes();
    assert(cart_mem_reserve(cart_host_memory(env.host), account, bytes, &t) == CART_OK);
    assert(cart_mem_commit(cart_host_memory(env.host), t, bytes) == CART_OK);
    cart_surface_desc_t *s = stub_reader_page(&reader, fmt, CART_REFRESH_QUALITY, t);
    assert(s);
    const cart_handle_t h = cart_handle_create(env.host, CART_TYPE_SURFACE, CART_SCOPE_APP, s,
                                               stub_reader_page_dtor, NULL);
    assert(h != CART_HANDLE_INVALID);
    *out = s;
    return h;
}

static cart_err_t show(cart_handle_t h)
{
    begin();
    cart_ui_put_value(&w, 2u, CART_UI_PROP_SURFACE, h);
    return send();
}

static uint32_t freed(void) { return atomic_load(&reader.pages_freed); }

static void test_raw_rows(void)
{
    static const cart_pixel_fmt_t fmts[] = {CART_PIX_I1, CART_PIX_I4};
    uint8_t guarded[FIXTURE_BYTES + 2u] = {0xEE};
    for (uint32_t i = 0u; i < 2u; ++i) {
        memcpy(guarded + 1, fixture_rows, FIXTURE_BYTES);
        guarded[FIXTURE_BYTES + 1u] = 0xEEu;
        cart_surface_desc_t s = {
            .width = fixture_width(fmts[i]), .height = FIXTURE_HEIGHT, .stride = FIXTURE_STRIDE,
            .fmt = fmts[i], .pixels = guarded + 1, .pixel_bytes = FIXTURE_BYTES
        };
        assert(fixture_matches(&s));
        /* Only the bits past the width and the padding byte change. */
        guarded[2] ^= fmts[i] == CART_PIX_I1 ? 0x7Fu : 0x0Fu;
        guarded[3] ^= 0xFFu;
        assert(fixture_matches(&s));
        guarded[1] ^= 0x10u;
        assert(!fixture_matches(&s));
    }
}

static void test_rejects_bad_surfaces(void)
{
    boot();
    canvas_tree();
    const cart_surface_desc_t *page;
    const cart_handle_t good = new_page(CART_PIX_I1, &page);
    assert(show(good) == CART_OK);
    const stub_ui_node_t *canvas = stub_ui_find(&ui, 2u);

    static cart_surface_desc_t bad[6];
    for (size_t i = 0u; i < 6u; ++i) {
        bad[i] = (cart_surface_desc_t){
            .width = 9u, .height = 2u, .stride = 3u, .fmt = CART_PIX_I1, .pixels = fixture_rows,
            .pixel_bytes = FIXTURE_BYTES
        };
    }
    bad[0].stride = 1u;              /* 9 pixels need 2 bytes */
    bad[1].pixel_bytes = 5u;
    bad[2].retain = page->retain;    /* one-sided callbacks */
    bad[3].release = page->release;
    bad[4].width = 0u;
    bad[5].pixels = NULL;
    for (size_t i = 0u; i < 6u; ++i) {
        const cart_handle_t h = cart_handle_create(env.host, CART_TYPE_SURFACE, CART_SCOPE_APP,
                                                   &bad[i], NULL, NULL);
        assert(show(h) == CART_ERR_INVALID);
        assert(canvas->surface == page);
        assert(cart_handle_release(env.host, h) == CART_OK);
        assert(show(h) == CART_ERR_NOT_FOUND); /* stale */
    }
    static cart_blob_desc_t blob = {fixture_rows, 6u};
    const cart_handle_t h = cart_handle_create(env.host, CART_TYPE_BLOB, CART_SCOPE_APP, &blob, NULL, NULL);
    assert(show(h) == CART_ERR_NOT_FOUND); /* wrong type */
    assert(canvas->surface == page && freed() == 0u);
    finish();
    assert(freed() == 1u);
}

/* The display is still reading page a while everything else lets go of it. */
static void test_lifetime(void)
{
    boot();
    canvas_tree();
    const cart_surface_desc_t *a, *b;
    const cart_handle_t ha = new_page(CART_PIX_I4, &a);
    const cart_handle_t hb = new_page(CART_PIX_I1, &b);
    assert(show(ha) == CART_OK);
    a->retain(a); /* asynchronous display read begins */
    assert(show(hb) == CART_OK);
    assert(cart_handle_release(env.host, ha) == CART_OK);
    assert(freed() == 0u && fixture_matches(a));

    b->retain(b);
    hl_post(&env, CART_EV_KEY, SCRIPT_LAUNCH_B, 0); /* unload reaps hb and the tree */
    (void)hl_settle(&env);
    assert(ui.tree.count == 0u && !cart_handle_get(env.host, hb, CART_TYPE_SURFACE));
    assert(freed() == 0u && fixture_matches(a) && fixture_matches(b));
    cart_mem_stats_t st;
    assert(cart_mem_snapshot(cart_host_memory(env.host), &st) == CART_OK);
    assert(st.active.committed_bytes == 0u); /* still charged to the old generation */
    assert(st.app_pool.committed_bytes == 2u * stub_reader_page_bytes());

    a->release(a);
    assert(freed() == 1u && fixture_matches(b));
    b->release(b);
    assert(freed() == 2u);
    finish();
    assert(freed() == 2u);
}

static void test_batches_are_atomic(void)
{
    static stub_ui_tree_t before;
    boot();
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_CANVAS, 1u);
    cart_ui_put_create(&w, 3u, CART_UI_COLUMN, 1u);
    cart_ui_put_create(&w, 4u, CART_UI_ROW, 3u);
    cart_ui_put_create(&w, 5u, CART_UI_TEXT, 4u);
    cart_ui_put_text(&w, 5u, CART_UI_PROP_TEXT, "before", 6u);
    assert(send() == CART_OK && ui.commits == 1u);
    const cart_surface_desc_t *page;
    const cart_handle_t h = new_page(CART_PIX_I1, &page);
    before = ui.tree;

    for (uint32_t i = 0u; i < 12u; ++i) {
        begin();
        cart_ui_put_text(&w, 5u, CART_UI_PROP_TEXT, "after", 5u); /* valid, must not stick */
        cart_ui_put_value(&w, 2u, CART_UI_PROP_SURFACE, h);
        cart_ui_put_remove(&w, 4u);
        cart_err_t want = CART_ERR_INVALID;
        switch (i) {
        case 0: cart_ui_put_create(&w, 3u, CART_UI_ROW, 1u); break;             /* ID in use */
        case 1: cart_ui_put_create(&w, 9u, CART_UI_SCREEN, 0u); break;          /* second Screen */
        case 2: cart_ui_put_create(&w, 9u, CART_UI_TEXT, 2u); break;            /* not a container */
        case 3: cart_ui_put_value(&w, 3u, CART_UI_PROP_SURFACE, h); break;      /* wrong kind */
        case 4: cart_ui_put_create(&w, 9u, CART_UI_ROW, 3u);
                cart_ui_put_move(&w, 3u, 9u, 0u); break;                        /* cycle */
        case 5: cart_ui_put_move(&w, 1u, 3u, 0u); break;                        /* move the Screen */
        case 6: cart_ui_put_head(&w, (cart_ui_cmd_op_t)99, 8u, 1u); break;      /* unknown op */
        case 7: cart_ui_put_remove(&w, 77u); want = CART_ERR_NOT_FOUND; break;
        case 8: cart_ui_put_create(&w, 9u, CART_UI_TEXT, 77u); want = CART_ERR_NOT_FOUND; break;
        case 9: cart_ui_put_remove(&w, 5u); want = CART_ERR_NOT_FOUND; break;   /* went with 4 */
        case 10: cart_ui_put_move(&w, 3u, 77u, 0u); want = CART_ERR_NOT_FOUND; break;
        default: cart_ui_put_value(&w, 2u, CART_UI_PROP_SURFACE, 12345u);
                 want = CART_ERR_NOT_FOUND; break;
        }
        assert(send() == want);
        assert(memcmp(&before, &ui.tree, sizeof(before)) == 0 && ui.commits == 1u);
    }
    assert(atomic_load(&reader.pages_made) == 1u && freed() == 0u);
    assert(cart_handle_release(env.host, h) == CART_OK);
    assert(freed() == 1u); /* failed batches kept no reference */

    begin();
    for (uint32_t id = 10u; id < 10u + 20u; ++id) cart_ui_put_create(&w, id, CART_UI_TEXT, 1u);
    assert(send() == CART_OK);
    for (uint32_t id = 30u; ui.tree.count < STUB_UI_NODES; ++id) {
        begin();
        cart_ui_put_create(&w, id, CART_UI_TEXT, 1u);
        assert(send() == CART_OK);
    }
    begin();
    cart_ui_put_create(&w, 999u, CART_UI_TEXT, 1u);
    assert(send() == CART_ERR_NOMEM && !stub_ui_find(&ui, 999u));
    finish();
}

static void test_order_and_subtrees(void)
{
    boot();
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_COLUMN, 1u);
    for (uint32_t id = 3u; id <= 5u; ++id) cart_ui_put_create(&w, id, CART_UI_ROW_BTN, 2u);
    cart_ui_put_create(&w, 6u, CART_UI_ROW, 1u);
    cart_ui_put_move(&w, 5u, 2u, 0u);                  /* 5 3 4 */
    cart_ui_put_move(&w, 3u, 2u, CART_UI_INDEX_END);   /* 5 4 3 */
    assert(send() == CART_OK);
    static const uint32_t order[] = {5u, 4u, 3u};
    for (uint32_t i = 0u; i < 3u; ++i) assert(stub_ui_child(&ui, 2u, i)->id == order[i]);
    assert(!stub_ui_child(&ui, 2u, 3u));

    begin();
    cart_ui_put_move(&w, 2u, 6u, 0u);
    cart_ui_put_remove(&w, 6u); /* takes 2 and its rows along */
    assert(send() == CART_OK);
    assert(ui.tree.count == 1u && stub_ui_find(&ui, 1u));

    begin(); /* swap the Screen in one batch, reusing an ID */
    cart_ui_put_remove(&w, 1u);
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    assert(send() == CART_OK && ui.tree.count == 1u);
    finish();
}

static cart_err_t get_size(uint32_t node_id, uint16_t *out_w, uint16_t *out_h)
{
    uint8_t req[CART_UI_SIZE_REQ_SIZE];
    uint8_t resp[CART_UI_SIZE_RESP_SIZE];
    cart_wr_t cw = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&cw, node_id);
    size_t len = sizeof(resp);
    const cart_mem_account_t account = {cart_host_app_gen(env.host), ui_id, CART_MEM_APP};
    const cart_err_t err = ui.svc.call_sync(ui.svc.ctx, env.host, account, CART_UI_OP_GET_SIZE,
                                            req, sizeof(req), resp, &len);
    if (err != CART_OK) return err;
    return cart_ui_size_decode(resp, len, out_w, out_h) ? CART_OK : CART_ERR_FAULT;
}

static void test_node_rules_and_size(void)
{
    static cart_blob_desc_t blob = {fixture_rows, 6u};
    const cart_surface_desc_t *p1, *p2;
    uint16_t sw = 0u, sh = 0u;
    boot();

    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_TOP_BAR, 1u);
    cart_ui_put_create(&w, 3u, CART_UI_CANVAS, 1u);
    cart_ui_put_create(&w, 4u, CART_UI_COLUMN, 1u);
    cart_ui_put_create(&w, 5u, CART_UI_SWITCH_ROW, 4u);
    cart_ui_put_create(&w, 6u, CART_UI_ROW_BTN, 4u);
    cart_ui_put_create(&w, 7u, CART_UI_LIST_VIEW, 1u);
    cart_ui_put_create(&w, 8u, CART_UI_ROW_BTN, 7u);
    cart_ui_put_create(&w, 9u, CART_UI_IMAGE, 4u);
    assert(send() == CART_OK);

    assert(get_size(1u, &sw, &sh) == CART_OK && sw == 480u && sh == 800u);
    assert(get_size(2u, &sw, &sh) == CART_OK && sw == 480u && sh == STUB_UI_TOP_BAR_HEIGHT);
    assert(get_size(3u, &sw, &sh) == CART_OK && sw == 480u && sh == 800u - STUB_UI_TOP_BAR_HEIGHT);
    assert(get_size(0u, &sw, &sh) == CART_ERR_INVALID);
    assert(get_size(99u, &sw, &sh) == CART_ERR_NOT_FOUND);

    begin();
    cart_ui_put_value(&w, 2u, CART_UI_PROP_VISIBLE, 0u);
    assert(send() == CART_OK);
    assert(get_size(3u, &sw, &sh) == CART_OK && sw == 480u && sh == 800u);

    /* Per-kind VALUE and parent-kind ITEM_INDEX rules. */
    begin();
    cart_ui_put_value(&w, 5u, CART_UI_PROP_VALUE, 2u);
    assert(send() == CART_ERR_INVALID);
    begin();
    cart_ui_put_value(&w, 5u, CART_UI_PROP_VALUE, 1u);
    assert(send() == CART_OK);
    begin();
    cart_ui_put_value(&w, 6u, CART_UI_PROP_ITEM_INDEX, 0u);
    assert(send() == CART_ERR_INVALID);
    begin();
    cart_ui_put_value(&w, 8u, CART_UI_PROP_ITEM_INDEX, 0u);
    assert(send() == CART_OK);

    /* Image switches cleanly between SURFACE and BLOB without leaking the old surface. */
    const cart_handle_t hs1 = new_page(CART_PIX_I1, &p1);
    const cart_handle_t hs2 = new_page(CART_PIX_I4, &p2);
    const cart_handle_t hb = cart_handle_create(env.host, CART_TYPE_BLOB, CART_SCOPE_APP,
                                              &blob, NULL, NULL);
    assert(hb != CART_HANDLE_INVALID);
    begin();
    cart_ui_put_value(&w, 9u, CART_UI_PROP_SURFACE, hs1);
    assert(send() == CART_OK && stub_ui_find(&ui, 9u)->surface == p1);
    assert(cart_handle_release(env.host, hs1) == CART_OK && freed() == 0u);

    begin();
    cart_ui_put_value(&w, 9u, CART_UI_PROP_BLOB, hb);
    assert(send() == CART_OK);
    assert(freed() == 1u && !stub_ui_find(&ui, 9u)->surface);
    assert(stub_ui_find(&ui, 9u)->value[CART_UI_PROP_SURFACE] == CART_HANDLE_INVALID);
    assert(stub_ui_find(&ui, 9u)->value[CART_UI_PROP_BLOB] == hb);

    begin();
    cart_ui_put_value(&w, 9u, CART_UI_PROP_SURFACE, hs2);
    assert(send() == CART_OK && stub_ui_find(&ui, 9u)->surface == p2);
    assert(stub_ui_find(&ui, 9u)->value[CART_UI_PROP_BLOB] == CART_HANDLE_INVALID);
    finish();
    assert(freed() == 2u);
}

int main(void)
{
    test_raw_rows();
    test_rejects_bad_surfaces();
    test_lifetime();
    test_batches_are_atomic();
    test_order_and_subtrees();
    test_node_rules_and_size();
    return 0;
}
