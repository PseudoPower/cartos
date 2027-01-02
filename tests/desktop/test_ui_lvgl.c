/* T16 on real LVGL: pixels, page lifetime, atomic batches, memory estimates,
 * touch and lists. */
#include "apps/app_echo.h"
#include "cart_pixel_font.h"
#include "cart_profile.h"
#include "cart_soft_panel.h"
#include "cart_ui_lvgl.h"
#include "pixel_fixture.h"
#include "stub_reader.h"

#include <stdio.h>

static const cart_manifest_t m_home = {.id = "home", .abi_ver = 1u, .arch = CART_ARCH_NATIVE,
    .ram_bytes = 1024u, .req_count = 1u, .requires_svc = {{"probe", 1u}}};
static const cart_manifest_t m_b = {.id = "b", .abi_ver = 1u, .arch = CART_ARCH_NATIVE,
    .ram_bytes = 1024u, .req_count = 1u, .requires_svc = {{"probe", 1u}}};
static const cart_static_app_t apps[] = {
    {"home", "Home", &m_home, &app_echo, true, NULL, NULL}, {"b", "B", &m_b, &app_echo, true, NULL, NULL}
};
static const cart_registry_t reg = {apps, 2u};

#define W 480
#define H 800

static hl_env_t          env;
static hl_probe_t        probe;
static cart_soft_panel_t panel;
static cart_ui_lvgl_t   *ui;
static cart_service_t    svc;
static stub_reader_t     reader;
static uint16_t          ui_id, reader_id;
static uint8_t           buf[CART_UI_BATCH_MAX];
static cart_wr_t         w;

static bool sounding;

static bool listen(void *ctx, int16_t *mono, size_t n, uint32_t *rate)
{
    (void)ctx;
    for (size_t i = 0u; i < n && sounding; ++i) mono[i] = (int16_t)(i % 44u < 22u ? 8000 : -8000); /* 1 kHz */
    *rate = 44100u;
    return sounding;
}

/* "full" has a black icon as made, "half" a grey one of half the size. */
static uint8_t black[CART_ICON_BYTES], grey[CART_ICON_BYTES / 4u];

static bool find_icon(void *ctx, const char *id, cart_icon_t *out)
{
    (void)ctx;
    memset(grey, 0x77, sizeof(grey));
    if (strcmp(id, "full") == 0) *out = (cart_icon_t){black, CART_ICON_SIDE};
    else if (strcmp(id, "half") == 0) *out = (cart_icon_t){grey, CART_ICON_SIDE / 2u};
    else return false;
    return true;
}

static bool two_tone, status_bar;

/* What was kept for "home": -1 nothing. Nothing for any other. */
static int kept = -1;
static uint32_t saves;

static bool load_full(void *ctx, const char *app_id, bool *out_on)
{
    (void)ctx;
    if (strcmp(app_id, "home") != 0 || kept < 0) return false;
    *out_on = kept != 0;
    return true;
}

static void save_full(void *ctx, const char *app_id, bool on)
{
    (void)ctx;
    assert(strcmp(app_id, "home") == 0);
    kept = on ? 1 : 0;
    ++saves;
}

static void boot_panel(uint16_t width, uint16_t height, cart_pixel_fmt_t fmt, uint32_t caps, const lv_font_t *font)
{
    hl_init(&env, &reg, "home", "home");
    hl_create(&env);
    hl_probe_init(&probe);
    hl_register(&env, &probe.svc, NULL);
    assert(cart_soft_panel_init(&panel, width, height, fmt) == CART_OK);
    const cart_ui_lvgl_cfg_t cfg = {
        .sys = env.cfg.sys,
        .panel = cart_soft_panel_interface(&panel, 220u, CART_UI_CAP_GRAY | caps),
        .fallback = font,
        .listen = {.read = font ? listen : NULL},
        .first_soft_key = font ? '3' : 0u,
        .icons = {.find = find_icon}, .two_tone = two_tone,
        .status_bar = status_bar, .full = {NULL, load_full, save_full}
    };
    assert(cart_ui_lvgl_create(&cfg, &ui) == CART_OK);
    cart_ui_lvgl_t *second = NULL;
    assert(cart_ui_lvgl_create(&cfg, &second) == CART_ERR_BUSY && !second);
    svc = cart_ui_lvgl_service(ui);
    svc.memory.max_app_bytes = 512u * KIB;
    hl_register(&env, &svc, &ui_id);
    stub_reader_init(&reader, &env, 1u);
    hl_register(&env, &reader.svc, &reader_id);
    hl_start(&env, "home");
}

static void boot(cart_pixel_fmt_t fmt) { boot_panel(W, H, fmt, CART_UI_CAP_TOUCH, NULL); }
static void boot_small(void)
{
    boot_panel(240u, 135u, CART_PIX_L8, (uint32_t)CART_UI_CAP_KEYS | (uint32_t)CART_UI_CAP_TOUCH, &cart_pixel_12);
}

static uint32_t freed(void) { return atomic_load(&reader.pages_freed); }

static void finish(void)
{
    cart_host_shutdown(env.host);
    cart_ui_lvgl_stats_t st;
    cart_ui_lvgl_stats(ui, &st);
    if (st.app_bytes != 0u) (void)fprintf(stderr, "%zu B left behind\n", st.app_bytes);
    assert(st.nodes == 0u && st.app_bytes == 0u && st.app_estimate == 0u);
    cart_ui_lvgl_destroy(ui);
    hl_finish(&env);
    stub_reader_deinit(&reader);
    cart_soft_panel_deinit(&panel);
}

static void begin(void) { w = cart_wr_init(buf, sizeof(buf)); }
static void text(uint32_t id, cart_ui_prop_t prop, const char *s) { cart_ui_put_text(&w, id, prop, s, strlen(s)); }

static cart_err_t send(void)
{
    cart_ui_put_commit(&w, CART_REFRESH_AUTO);
    assert(!w.bad);
    const cart_mem_account_t account = {cart_host_app_gen(env.host), ui_id, CART_MEM_APP};
    const cart_err_t err = svc.call_sync(svc.ctx, env.host, account, CART_UI_OP_APPLY_BATCH, buf, w.len, NULL, NULL);
    cart_ui_lvgl_stats_t st;
    cart_ui_lvgl_stats(ui, &st);
    if (st.app_bytes > st.app_estimate) {
        (void)fprintf(stderr, "%u nodes take %zu, estimated %zu\n", st.nodes, st.app_bytes, st.app_estimate);
        assert(false);
    }
    return err;
}

static cart_err_t size_of(uint32_t id, uint16_t *out_w, uint16_t *out_h)
{
    uint8_t req[4], resp[4];
    cart_wr_t q = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&q, id);
    size_t len = sizeof(resp);
    const cart_mem_account_t account = {cart_host_app_gen(env.host), ui_id, CART_MEM_APP};
    const cart_err_t err = svc.call_sync(svc.ctx, env.host, account, CART_UI_OP_GET_SIZE, req, 4u, resp, &len);
    if (err == CART_OK) assert(cart_ui_size_decode(resp, len, out_w, out_h));
    return err;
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

/* Screen 1 > Canvas 2 */
static void canvas_tree(void)
{
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_CANVAS, 1u);
    assert(send() == CART_OK);
}

static cart_err_t show(cart_handle_t h)
{
    begin();
    cart_ui_put_value(&w, 2u, CART_UI_PROP_SURFACE, h);
    return send();
}

/* The fixture at the top left and white everywhere else. */
static void expect_fixture(cart_pixel_fmt_t fmt)
{
    for (uint32_t y = 0u; y < 40u; ++y) {
        for (uint32_t x = 0u; x < 40u; ++x) {
            uint32_t want = 255u;
            if (y < FIXTURE_HEIGHT && x < fixture_width(fmt)) {
                const char c = fmt == CART_PIX_I1 ? fixture_i1[y][x] : fixture_i4[y][x];
                want = fmt == CART_PIX_I1 ? (c == '1' ? 255u : 0u)
                                          : (uint32_t)(strchr("0123456789ABCDEF", c) - "0123456789ABCDEF") * 17u;
            }
            assert(cart_soft_panel_grey(&panel, x, y) == want);
        }
    }
}

static void test_pixels(void)
{
    static const cart_pixel_fmt_t shown[] = {CART_PIX_I1, CART_PIX_I4};
    static const cart_pixel_fmt_t panels[] = {CART_PIX_L8, CART_PIX_I4};
    for (uint32_t p = 0u; p < 2u; ++p) {
        boot(panels[p]);
        canvas_tree();
        for (uint32_t i = 0u; i < 2u; ++i) {
            const cart_surface_desc_t *s;
            const cart_handle_t h = new_page(shown[i], &s);
            assert(show(h) == CART_OK);
            const uint32_t frames = panel.frames;
            assert(cart_ui_lvgl_tick(ui) == CART_UI_LVGL_IDLE);
            assert(panel.frames == frames + 1u);
            expect_fixture(shown[i]);
            (void)cart_ui_lvgl_tick(ui);
            assert(panel.frames == frames + 1u); /* nothing changed, nothing drawn */
            memset(panel.pixels, 0, (size_t)panel.stride * panel.height);
            cart_ui_lvgl_redraw(ui, CART_REFRESH_FULL); /* the host had something else there */
            (void)cart_ui_lvgl_tick(ui);
            assert(panel.frames == frames + 2u && panel.hint == CART_REFRESH_FULL);
            expect_fixture(shown[i]);
        }
        finish();
    }

    /* A page larger than the conversion buffer, with a stride of its own. */
    enum { PW = W, PH = H, PS = W + 7 };
    static uint8_t big[PS * PH];
    for (uint32_t i = 0u; i < sizeof(big); ++i) big[i] = (uint8_t)(i % PS < PW ? (i % PS * 7u + i / PS * 13u) : 0xEEu);
    static cart_surface_desc_t page = {.width = PW, .height = PH, .stride = PS, .fmt = CART_PIX_L8, .pixels = big,
                                       .pixel_bytes = sizeof(big)};
    boot(CART_PIX_L8);
    canvas_tree();
    assert(show(cart_handle_create(env.host, CART_TYPE_SURFACE, CART_SCOPE_APP, &page, NULL, NULL)) == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    for (uint32_t y = 0u; y < PH; ++y) {
        for (uint32_t x = 0u; x < PW; ++x) assert(cart_soft_panel_grey(&panel, x, y) == big[y * PS + x]);
    }
    finish();
}

static uint32_t charged(void)
{
    cart_mem_stats_t m;
    assert(cart_mem_snapshot(cart_host_memory(env.host), &m) == CART_OK);
    assert(m.active.reserved_bytes == 0u);
    return m.active.committed_bytes;
}

static cart_err_t upload(size_t capacity, cart_handle_t *out)
{
    static uint8_t pixels[CART_UI_SURFACE_HEAD_SIZE + CART_UI_SURFACE_MAX_BYTES];
    cart_wr_t q = cart_wr_init(pixels, sizeof(pixels));
    const cart_ui_surface_head_t head = {512u, 512u, 512u, CART_PIX_L8, CART_REFRESH_FAST};
    cart_ui_surface_head_encode(&q, &head);
    uint8_t resp[4];
    const cart_mem_account_t account = {cart_host_app_gen(env.host), ui_id, CART_MEM_APP};
    pixels[q.len] = 51u;
    const cart_err_t err = svc.call_sync(svc.ctx, env.host, account, CART_UI_OP_SURFACE, pixels,
                                         sizeof(pixels), resp, &capacity);
    pixels[q.len] = 0u;
    if (err == CART_OK) {
        cart_rd_t r = cart_rd_init(resp, capacity);
        *out = cart_rd_u32(&r);
        assert(cart_rd_done(&r) && *out != CART_HANDLE_INVALID);
    }
    return err;
}

static void test_upload(void)
{
    boot(CART_PIX_L8);
    canvas_tree();
    const uint32_t tree = charged();
    cart_handle_t h = 0u;
    env.fail_allocs = 1u;
    assert(upload(3u, &h) == CART_ERR_OVERFLOW);
    assert(upload(4u, &h) == CART_ERR_NOMEM && charged() == tree);
    assert(upload(4u, &h) == CART_OK && charged() > tree + CART_UI_SURFACE_MAX_BYTES);
    assert(show(h) == CART_OK && cart_handle_release(env.host, h) == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    assert(cart_soft_panel_grey(&panel, 0u, 0u) == 51u);
    const uint32_t pinned = charged();
    assert(upload(4u, &h) == CART_ERR_QUOTA && charged() == pinned);
    assert(show(0u) == CART_OK && charged() == tree);
    assert(upload(4u, &h) == CART_OK && show(h) == CART_OK);
    finish(); /* handle and tree still own the frame */
}

static void test_lifetime(void)
{
    boot(CART_PIX_L8);
    canvas_tree();
    const cart_surface_desc_t *a, *b;
    const cart_handle_t ha = new_page(CART_PIX_I4, &a), hb = new_page(CART_PIX_I1, &b);
    assert(show(ha) == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    a->retain(a); /* a slow reader */
    assert(show(hb) == CART_OK);
    assert(cart_handle_release(env.host, ha) == CART_OK);
    assert(freed() == 0u && fixture_matches(a));
    (void)cart_ui_lvgl_tick(ui);
    expect_fixture(CART_PIX_I1);

    b->retain(b);
    const uint32_t frames = panel.frames;
    hl_post(&env, CART_EV_KEY, ECHO_LAUNCH_B, 0);
    (void)hl_settle(&env);
    (void)cart_ui_lvgl_tick(ui);
    assert(panel.frames == frames); /* the last picture stays until b draws */
    assert(freed() == 0u && fixture_matches(a) && fixture_matches(b));
    cart_mem_stats_t st;
    assert(cart_mem_snapshot(cart_host_memory(env.host), &st) == CART_OK);
    assert(st.active.committed_bytes == 0u);
    assert(st.app_pool.committed_bytes == 2u * stub_reader_page_bytes()); /* widgets are gone, pages pinned */
    a->release(a);
    assert(freed() == 1u);
    b->release(b);
    assert(freed() == 2u);
    canvas_tree();
    (void)cart_ui_lvgl_tick(ui);
    assert(panel.frames == frames + 1u && cart_soft_panel_grey(&panel, 0u, 0u) == 255u);
    finish();
    assert(freed() == 2u);
}

static void test_batches_are_atomic(void)
{
    static uint8_t before[W * H];
    boot(CART_PIX_L8);
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_CANVAS, 1u);
    cart_ui_put_create(&w, 3u, CART_UI_COLUMN, 1u);
    cart_ui_put_create(&w, 4u, CART_UI_ROW, 3u);
    cart_ui_put_create(&w, 5u, CART_UI_TEXT, 4u);
    cart_ui_put_create(&w, 6u, CART_UI_IMAGE, 3u);
    text(5u, CART_UI_PROP_TEXT, "before");
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    memcpy(before, panel.pixels, sizeof(before));
    const cart_surface_desc_t *page;
    const cart_handle_t h = new_page(CART_PIX_I1, &page);
    static cart_blob_desc_t blob = {fixture_rows, 6u};
    const cart_handle_t hb = cart_handle_create(env.host, CART_TYPE_BLOB, CART_SCOPE_APP, &blob, NULL, NULL);
    static cart_surface_desc_t bad = {.width = 9u, .height = 2u, .stride = 1u, .fmt = CART_PIX_I1,
                                      .pixels = fixture_rows, .pixel_bytes = FIXTURE_BYTES};
    const cart_handle_t hbad = cart_handle_create(env.host, CART_TYPE_SURFACE, CART_SCOPE_APP, &bad, NULL, NULL);
    cart_ui_lvgl_stats_t was, now;
    cart_ui_lvgl_stats(ui, &was);

    for (uint32_t i = 0u; i < 16u; ++i) {
        begin();
        text(5u, CART_UI_PROP_TEXT, "after"); /* valid, must not stick */
        cart_ui_put_value(&w, 2u, CART_UI_PROP_SURFACE, h);
        cart_ui_put_remove(&w, 4u);
        cart_err_t want = CART_ERR_INVALID;
        switch (i) {
        case 0: cart_ui_put_create(&w, 3u, CART_UI_ROW, 1u); break;
        case 1: cart_ui_put_create(&w, 9u, CART_UI_SCREEN, 0u); break;
        case 2: cart_ui_put_create(&w, 9u, CART_UI_TEXT, 2u); break;
        case 3: cart_ui_put_value(&w, 3u, CART_UI_PROP_SURFACE, h); break;
        case 4: cart_ui_put_create(&w, 9u, CART_UI_ROW, 3u); cart_ui_put_move(&w, 3u, 9u, 0u); break;
        case 5: cart_ui_put_move(&w, 1u, 3u, 0u); break;
        case 6: cart_ui_put_head(&w, (cart_ui_cmd_op_t)99, 8u, 1u); break;
        case 7: cart_ui_put_remove(&w, 77u); want = CART_ERR_NOT_FOUND; break;
        case 8: cart_ui_put_create(&w, 9u, CART_UI_TEXT, 77u); want = CART_ERR_NOT_FOUND; break;
        case 9: cart_ui_put_remove(&w, 5u); want = CART_ERR_NOT_FOUND; break;
        case 10: cart_ui_put_move(&w, 3u, 77u, 0u); want = CART_ERR_NOT_FOUND; break;
        case 11: cart_ui_put_value(&w, 2u, CART_UI_PROP_SURFACE, 12345u); want = CART_ERR_NOT_FOUND; break;
        case 12: cart_ui_put_value(&w, 2u, CART_UI_PROP_SURFACE, hb); want = CART_ERR_NOT_FOUND; break;
        case 13: cart_ui_put_value(&w, 2u, CART_UI_PROP_SURFACE, hbad); break;
        case 14: cart_ui_put_value(&w, 6u, CART_UI_PROP_BLOB, hb); want = CART_ERR_VERSION; break; /* image.v1 */
        default: /* more pills than anyone's memory */
            cart_ui_put_create(&w, 9u, CART_UI_PILL_GROUP, 3u);
            for (uint32_t k = 0u; k < 3u; ++k) {
                static char many[1000];
                memset(many, '\n', sizeof(many));
                cart_ui_put_text(&w, 9u, CART_UI_PROP_OPTIONS, many, sizeof(many));
            }
            want = CART_ERR_QUOTA;
            break;
        }
        assert(send() == want);
        cart_ui_lvgl_stats(ui, &now);
        assert(now.nodes == was.nodes && now.app_bytes == was.app_bytes && now.app_estimate == was.app_estimate);
        assert(cart_ui_lvgl_find(ui, "before", NULL, NULL) && !cart_ui_lvgl_find(ui, "after", NULL, NULL));
        (void)cart_ui_lvgl_tick(ui);
        assert(memcmp(before, panel.pixels, sizeof(before)) == 0);
    }
    assert(freed() == 0u && cart_handle_release(env.host, h) == CART_OK);
    assert(freed() == 1u); /* failed batches kept no reference */
    finish();
}

/* No memory for an application's widgets: nothing appears, and the next try works. */
static void test_quota(void)
{
    boot(CART_PIX_L8);
    const cart_mem_account_t other = {cart_host_app_gen(env.host), reader_id, CART_MEM_APP};
    cart_mem_ticket_t t;
    assert(cart_mem_reserve(cart_host_memory(env.host), other, MIB - 64u * KIB, &t) == CART_OK);
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    assert(send() == CART_ERR_QUOTA);
    cart_ui_lvgl_stats_t st;
    cart_ui_lvgl_stats(ui, &st);
    assert(st.nodes == 0u && st.app_bytes == 0u);
    assert(cart_mem_release(cart_host_memory(env.host), t) == CART_OK);
    canvas_tree();
    cart_mem_stats_t m;
    assert(cart_mem_snapshot(cart_host_memory(env.host), &m) == CART_OK);
    assert(m.active.committed_bytes == CART_UI_LVGL_APP_BYTES);
    finish();
}

/* Every kind, with everything set and much text, costs no more than estimated.
 * send() compares after each batch. */
static void test_estimates(bool small)
{
    static char lots[CART_UI_TEXT_MAX];
    memset(lots, 'm', sizeof(lots));
    for (uint32_t kind = CART_UI_TOP_BAR; kind <= (small ? CART_UI_PROGRESS : CART_UI_TEXT_INPUT); ++kind) {
        if (small) boot_small();
        else boot(CART_PIX_L8);
        begin();
        cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
        cart_ui_put_create(&w, 2u, CART_UI_COLUMN, 1u);
        cart_ui_put_create(&w, 3u, CART_UI_ROW, 1u);
        assert(send() == CART_OK);
        cart_err_t err = CART_OK;
        uint32_t made = 0u;
        for (uint32_t id = 10u; err == CART_OK; ++id) {
            begin();
            cart_ui_put_create(&w, id, (cart_ui_kind_t)kind, id % 2u ? 2u : 3u);
            for (uint32_t p = CART_UI_PROP_TEXT; p <= CART_UI_PROP_STYLE; ++p) {
                if (!cart_ui_prop_allowed(kind, p) || p == CART_UI_PROP_ITEM_INDEX || p == CART_UI_PROP_SURFACE ||
                    p == CART_UI_PROP_BLOB) {
                    continue;
                }
                if (p == CART_UI_PROP_OPTIONS) text(id, CART_UI_PROP_OPTIONS, "one\ntwo\nthree\n四");
                else if (cart_ui_prop_is_text(p)) cart_ui_put_text(&w, id, (cart_ui_prop_t)p, lots, id % 5u * 200u);
                else cart_ui_put_value(&w, id, (cart_ui_prop_t)p, 1u);
            }
            if (kind == CART_UI_TEXT) cart_ui_put_value(&w, id, CART_UI_PROP_FONT_PX, 20u + id % 8u);
            err = send();
            if (err == CART_OK) ++made;
            else assert(err == CART_ERR_QUOTA);
        }
        assert(made >= 20u); /* and the estimate leaves room for real screens */
        (void)cart_ui_lvgl_tick(ui);
        finish();
    }
}

static void test_bar_estimates(void)
{
    boot_small();
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_KEY_BAR, 1u);
    for (uint32_t id = 3u; id < 8u; ++id) {
        cart_ui_put_create(&w, id, CART_UI_ROW_BTN, 2u);
        text(id, CART_UI_PROP_TEXT, id == 3u ? "" : "上一首");
        text(id, CART_UI_PROP_DETAIL, "not shown");
        cart_ui_put_value(&w, id, CART_UI_PROP_KEY, CART_KEY_UP);
    }
    assert(send() == CART_OK); /* compares */
    (void)cart_ui_lvgl_tick(ui);
    finish();
}

static void test_tile_estimates(bool small)
{
    if (small) boot_small();
    else boot(CART_PIX_L8);
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_LIST_VIEW, 1u);
    cart_ui_put_value(&w, 2u, CART_UI_PROP_STYLE, 1u);
    cart_ui_put_value(&w, 2u, CART_UI_PROP_ITEM_COUNT, 40u);
    assert(send() == CART_OK);
    for (uint32_t i = 0u; i < 24u; ++i) { /* as many as the launcher makes */
        begin();
        cart_ui_put_create(&w, 10u + i, CART_UI_ROW_BTN, 2u);
        cart_ui_put_value(&w, 10u + i, CART_UI_PROP_ITEM_INDEX, i);
        text(10u + i, CART_UI_PROP_TEXT, i % 2u ? "应用" : "an application with a long name");
        text(10u + i, CART_UI_PROP_ICON, i % 3u ? "full" : "none");
        assert(send() == CART_OK); /* compares */
    }
    (void)cart_ui_lvgl_tick(ui);
    finish();
}

/* ---- Touch ---- */

static uint32_t seen; /* events already checked */

static void none(void)
{
    (void)hl_settle(&env);
    assert(hl_probe_count(&probe, CART_EV_UI) == seen);
}

static cart_ui_event_t next(void)
{
    (void)hl_settle(&env);
    const hl_report_t *r = hl_probe_find(&probe, CART_EV_UI, seen++);
    assert(r);
    cart_event_t ev = {.type = CART_EV_UI, .source_svc_id = ui_id, .payload_len = (uint16_t)(r->len - 8u)};
    memcpy(&ev.arg0, r->data, 4u);
    memcpy(&ev.arg1, r->data + 4, 4u);
    memcpy(ev.payload, r->data + 8, ev.payload_len);
    cart_ui_event_t e;
    assert(cart_ui_event_decode(&ev, ui_id, &e));
    return e;
}

static void expect(cart_ui_event_kind_t kind, uint32_t node, int32_t value)
{
    const cart_ui_event_t e = next();
    assert(e.kind == kind && e.node_id == node && e.value == value);
}

static void tap(int32_t x, int32_t y)
{
    cart_ui_lvgl_pointer(ui, x, y, true);
    cart_ui_lvgl_pointer(ui, x + 2, y - 1, true);
    cart_ui_lvgl_pointer(ui, x + 2, y - 1, false);
}

static void tap_text(const char *s)
{
    int32_t x = 0, y = 0;
    const bool there = cart_ui_lvgl_find(ui, s, &x, &y);
    if (!there) (void)fprintf(stderr, "not there: %s\n", s);
    assert(there);
    tap(x, y);
}

static void swipe(int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
    cart_ui_lvgl_pointer(ui, x0, y0, true);
    cart_ui_lvgl_pointer(ui, (x0 + x1) / 2, (y0 + y1) / 2, true);
    cart_ui_lvgl_pointer(ui, x1, y1, true);
    cart_ui_lvgl_pointer(ui, x1, y1, false);
}

static void test_touch(void)
{
    boot(CART_PIX_I4);
    seen = 0u;
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_TOP_BAR, 1u);
    text(2u, CART_UI_PROP_TEXT, "Title");
    cart_ui_put_create(&w, 3u, CART_UI_ROW_BTN, 1u);
    text(3u, CART_UI_PROP_TEXT, "Open");
    text(3u, CART_UI_PROP_DETAIL, "detail");
    cart_ui_put_create(&w, 4u, CART_UI_SWITCH_ROW, 1u);
    text(4u, CART_UI_PROP_TEXT, "Switch");
    cart_ui_put_create(&w, 5u, CART_UI_PILL_GROUP, 1u);
    text(5u, CART_UI_PROP_OPTIONS, "aa\nbb\ncc");
    cart_ui_put_value(&w, 5u, CART_UI_PROP_VALUE, 1u);
    cart_ui_put_create(&w, 6u, CART_UI_CANVAS, 1u);
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);

    tap_text("Open");
    expect(CART_UI_EV_CLICK, 3u, 0);
    tap_text("detail");
    expect(CART_UI_EV_CLICK, 3u, 0);
    tap_text("Title");
    none();
    tap_text("Switch");
    expect(CART_UI_EV_TOGGLE_CHANGED, 4u, 1);
    tap_text("Switch");
    expect(CART_UI_EV_TOGGLE_CHANGED, 4u, 0);
    tap_text("cc");
    expect(CART_UI_EV_PILL_SELECTED, 5u, 2);
    tap_text("cc"); /* already chosen */
    none();
    tap_text("aa");
    expect(CART_UI_EV_PILL_SELECTED, 5u, 0);

    uint16_t cw = 0u, ch = 0u;
    assert(size_of(6u, &cw, &ch) == CART_OK && cw == W && ch > 300u);
    const int32_t y = H - ch / 2;
    tap(20, y);
    expect(CART_UI_EV_SWIPE_PAGE, 6u, -1);
    tap(W - 20, y);
    expect(CART_UI_EV_SWIPE_PAGE, 6u, 1);
    tap(W / 2, y);
    expect(CART_UI_EV_CLICK, 6u, 0);
    swipe(300, y, 100, y + 20);
    expect(CART_UI_EV_SWIPE_PAGE, 6u, 1);
    swipe(100, y, 300, y);
    expect(CART_UI_EV_SWIPE_PAGE, 6u, -1);
    swipe(300, y, 290, y - 150); /* vertical */
    none();
    swipe(300, y, 270, y); /* neither a tap nor far enough */
    none();
    assert(cart_ui_lvgl_turn(ui, 1));
    expect(CART_UI_EV_SWIPE_PAGE, 6u, 1);

    /* Long press replaces the click. */
    cart_ui_lvgl_pointer(ui, W / 2, y, true);
    const uint32_t wait = cart_ui_lvgl_tick(ui);
    assert(wait > 0u && wait <= 500u);
    env.now_us += 1000u * wait;
    (void)cart_ui_lvgl_tick(ui);
    cart_ui_lvgl_pointer(ui, W / 2, y, false);
    expect(CART_UI_EV_LONG_PRESS, 6u, 0);
    none();

    /* Disabled and removed nodes stay silent. */
    begin();
    cart_ui_put_value(&w, 3u, CART_UI_PROP_ENABLED, 0u);
    assert(send() == CART_OK);
    tap_text("Open");
    none();
    int32_t sx = 0, sy = 0;
    assert(cart_ui_lvgl_find(ui, "Switch", &sx, &sy));
    cart_ui_lvgl_pointer(ui, sx, sy, true);
    begin();
    cart_ui_put_remove(&w, 4u);
    assert(send() == CART_OK);
    cart_ui_lvgl_pointer(ui, sx, sy, false);
    none();

    /* A sheet takes every touch and key. Outside its panel it asks to go. */
    begin();
    cart_ui_put_create(&w, 20u, CART_UI_BOTTOM_SHEET, 1u);
    text(20u, CART_UI_PROP_TEXT, "Sheet");
    cart_ui_put_create(&w, 21u, CART_UI_ROW_BTN, 20u);
    text(21u, CART_UI_PROP_TEXT, "Inside");
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    assert(size_of(6u, &cw, &ch) == CART_OK && cw == W); /* floats, moves nothing */
    tap_text("Inside");
    expect(CART_UI_EV_CLICK, 21u, 0);
    tap_text("Sheet");
    none();
    assert(!cart_ui_lvgl_turn(ui, 1));
    tap(W / 2, 30);
    expect(CART_UI_EV_SHEET_DISMISSED, 20u, 0);
    cart_ui_lvgl_pointer(ui, W / 2, 20, true); /* by a finger that slips too, but not from or to the panel */
    cart_ui_lvgl_pointer(ui, W / 2 + 40, 24, true);
    cart_ui_lvgl_pointer(ui, W / 2 + 40, 24, false);
    expect(CART_UI_EV_SHEET_DISMISSED, 20u, 0);
    begin();
    cart_ui_put_remove(&w, 20u);
    assert(send() == CART_OK);
    assert(cart_ui_lvgl_turn(ui, -1));
    expect(CART_UI_EV_SWIPE_PAGE, 6u, -1);

    /* The host's notice covers it all. */
    cart_ui_lvgl_notice(ui, "Stopped", "why");
    (void)cart_ui_lvgl_tick(ui);
    assert(cart_ui_lvgl_find(ui, "why", NULL, NULL) && !cart_ui_lvgl_find(ui, "Open", NULL, NULL));
    tap(W / 2, y);
    none();
    cart_ui_lvgl_notice(ui, NULL, NULL);
    assert(cart_ui_lvgl_find(ui, "aa", NULL, NULL));
    finish();
}

static void rows(uint32_t from, uint32_t n)
{
    for (uint32_t i = from; i < from + n; ++i) {
        char name[16];
        (void)snprintf(name, sizeof(name), "item-%u.", i);
        cart_ui_put_create(&w, 1000u + i, CART_UI_ROW_BTN, 2u);
        cart_ui_put_value(&w, 1000u + i, CART_UI_PROP_ITEM_INDEX, i);
        text(1000u + i, CART_UI_PROP_TEXT, name);
    }
}

static void test_list(void)
{
    boot_panel(W, H, CART_PIX_L8, 0u, NULL); /* ten of the lower rows of a device without touch */
    seen = 0u;
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_LIST_VIEW, 1u);
    cart_ui_put_value(&w, 2u, CART_UI_PROP_ITEM_COUNT, 23u);
    cart_ui_put_value(&w, 2u, CART_UI_PROP_PAGE_SIZE, 10u);
    assert(send() == CART_OK);
    cart_ui_event_t e = next();
    assert(e.kind == CART_UI_EV_LIST_REQUEST_RANGE && e.node_id == 2u && e.start == 0u && e.count == 10u);
    const uint32_t frames = panel.frames;
    (void)cart_ui_lvgl_tick(ui);
    assert(panel.frames == frames); /* with its items, not before */
    begin();
    rows(0u, 10u);
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    assert(panel.frames == frames + 1u);
    begin();
    text(1009u, CART_UI_PROP_TEXT, "item-9.");
    cart_ui_put_value(&w, 1009u, CART_UI_PROP_ITEM_INDEX, 9u);
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    assert(panel.frames == frames + 1u); /* the same again */
    none(); /* asked once */
    assert(cart_ui_lvgl_find(ui, "item-9.", NULL, NULL) && cart_ui_lvgl_find(ui, "1 / 3", NULL, NULL));

    swipe(300, 300, 300, 100); /* starts on a row */
    e = next();
    assert(e.start == 10u && e.count == 10u);
    assert(!cart_ui_lvgl_find(ui, "item-9.", NULL, NULL));
    begin();
    rows(10u, 10u);
    assert(send() == CART_OK);
    int32_t y10 = 0, y11 = 0;
    assert(cart_ui_lvgl_find(ui, "item-10.", NULL, &y10) && cart_ui_lvgl_find(ui, "item-11.", NULL, &y11));
    assert(y10 < y11);
    tap_text("item-11.");
    expect(CART_UI_EV_CLICK, 1011u, 0);
    assert(cart_ui_lvgl_turn(ui, 1));
    e = next();
    assert(e.start == 20u && e.count == 3u);
    assert(cart_ui_lvgl_turn(ui, 1)); /* already at the end */
    none();

    /* A queue without room: the request is repeated, and only the last one. */
    const cart_event_t noise = {.type = CART_EV_KEY, .target_app_gen = cart_host_app_gen(env.host), .arg0 = 1u};
    uint32_t stuffed = 0u;
    while (cart_post_event(env.host, &noise) == CART_OK) ++stuffed;
    assert(stuffed > 0u);
    assert(cart_ui_lvgl_turn(ui, -1) && cart_ui_lvgl_turn(ui, -1));
    assert(cart_ui_lvgl_tick(ui) != CART_UI_LVGL_IDLE);
    none();
    assert(cart_ui_lvgl_tick(ui) <= 300u); /* the picture waits for the items, but not for ever */
    env.now_us += 300000u;
    assert(cart_ui_lvgl_tick(ui) == CART_UI_LVGL_IDLE);
    e = next();
    assert(e.start == 0u && e.count == 10u);
    none();

    /* Fewer items pull the page back. */
    assert(cart_ui_lvgl_turn(ui, 1));
    (void)next();
    begin();
    cart_ui_put_value(&w, 2u, CART_UI_PROP_ITEM_COUNT, 4u);
    assert(send() == CART_OK);
    e = next();
    assert(e.start == 0u && e.count == 4u);
    assert(cart_ui_lvgl_find(ui, "item-3.", NULL, NULL) && !cart_ui_lvgl_find(ui, "item-4.", NULL, NULL));
    finish();
}

static void test_order(void)
{
    boot(CART_PIX_L8);
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_COLUMN, 1u);
    static const char *const names[] = {"n3", "n4", "n5"};
    for (uint32_t i = 0u; i < 3u; ++i) {
        cart_ui_put_create(&w, 3u + i, CART_UI_TEXT, 2u);
        text(3u + i, CART_UI_PROP_TEXT, names[i]);
    }
    cart_ui_put_create(&w, 6u, CART_UI_COLUMN, 1u);
    cart_ui_put_move(&w, 5u, 2u, 0u);
    cart_ui_put_move(&w, 3u, 2u, CART_UI_INDEX_END); /* 5 4 3 */
    assert(send() == CART_OK);
    int32_t y3 = 0, y4 = 0, y5 = 0;
    assert(cart_ui_lvgl_find(ui, "n3", NULL, &y3) && cart_ui_lvgl_find(ui, "n4", NULL, &y4) &&
           cart_ui_lvgl_find(ui, "n5", NULL, &y5));
    assert(y5 < y4 && y4 < y3);
    begin();
    cart_ui_put_move(&w, 4u, 6u, 0u);
    assert(send() == CART_OK);
    assert(cart_ui_lvgl_find(ui, "n3", NULL, &y3) && cart_ui_lvgl_find(ui, "n4", NULL, &y4) && y3 < y4);
    begin();
    cart_ui_put_move(&w, 2u, 6u, 0u);
    cart_ui_put_remove(&w, 6u);
    assert(send() == CART_OK);
    assert(!cart_ui_lvgl_find(ui, "n", NULL, NULL));
    begin(); /* swap the Screen in one batch, reusing its ID */
    cart_ui_put_remove(&w, 1u);
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    assert(send() == CART_OK);
    uint16_t sw = 0u, sh = 0u;
    assert(size_of(1u, &sw, &sh) == CART_OK && sw == W && sh == H);
    assert(size_of(2u, &sw, &sh) == CART_ERR_NOT_FOUND);
    finish();
}

static void key(uint32_t k) { assert(cart_ui_lvgl_key(ui, k)); }
static bool on(const char *s) { return cart_ui_lvgl_focused(ui, s); }

static void small_rows(uint32_t first, uint32_t count)
{
    begin();
    rows(first, count);
    assert(send() == CART_OK);
}

/* Screen 1 > Row 3 > A 4, B 5 (disabled), C 6; List 2 of 12 items */
static void test_keys(void)
{
    boot_small();
    seen = 0u;
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 3u, CART_UI_ROW, 1u);
    static const char *const names[] = {"AA", "BB", "CC"};
    for (uint32_t i = 0u; i < 3u; ++i) {
        cart_ui_put_create(&w, 4u + i, CART_UI_ROW_BTN, 3u);
        text(4u + i, CART_UI_PROP_TEXT, names[i]);
    }
    cart_ui_put_value(&w, 5u, CART_UI_PROP_ENABLED, 0u);
    assert(send() == CART_OK);
    assert(on("AA")); /* all there is, until the list comes */
    begin();
    cart_ui_put_create(&w, 2u, CART_UI_LIST_VIEW, 1u);
    cart_ui_put_value(&w, 2u, CART_UI_PROP_ITEM_COUNT, 12u);
    cart_ui_put_value(&w, 2u, CART_UI_PROP_PAGE_SIZE, 5u);
    assert(send() == CART_OK);
    cart_ui_event_t e = next();
    assert(e.start == 0u && e.count == 5u && !on("AA"));
    key(CART_KEY_DOWN); /* ahead of the rows */
    small_rows(0u, 5u);
    assert(on("item-1.") && !cart_ui_lvgl_find(ui, "1 / 3", NULL, NULL));
    (void)cart_ui_lvgl_tick(ui);

    /* In reverse, and only there. */
    int32_t x = 0, y = 0;
    assert(cart_ui_lvgl_find(ui, "item-1.", &x, &y));
    assert(cart_soft_panel_grey(&panel, 238u, (uint32_t)y) == 0u);
    assert(cart_soft_panel_grey(&panel, 238u, (uint32_t)y + 16u) == 255u);

    /* By item over the end of the page, and by page. */
    for (uint32_t i = 0u; i < 4u; ++i) key(CART_KEY_DOWN);
    e = next();
    assert(e.start == 5u && e.count == 5u && !on("item"));
    key(CART_KEY_SELECT); /* nothing there yet */
    none();
    small_rows(5u, 5u);
    assert(on("item-5."));
    key(CART_KEY_SELECT);
    expect(CART_UI_EV_CLICK, 1005u, 0);
    key(CART_KEY_RIGHT);
    e = next();
    assert(e.start == 10u && e.count == 2u);
    small_rows(10u, 2u);
    assert(on("item-10."));
    key(CART_KEY_RIGHT);
    key(CART_KEY_DOWN);
    key(CART_KEY_DOWN); /* the end, nothing below */
    assert(on("item-11."));
    key(CART_KEY_LEFT);
    (void)next(); /* the rows are still there */
    assert(on("item-6."));
    key(CART_KEY_LEFT);
    (void)next();
    key(CART_KEY_UP);
    assert(on("item-0."));

    /* A row that cannot be pressed can be passed. */
    begin();
    cart_ui_put_value(&w, 1001u, CART_UI_PROP_ENABLED, 0u);
    assert(send() == CART_OK);
    key(CART_KEY_DOWN);
    assert(on("item-1."));
    key(CART_KEY_SELECT);
    none();
    key(CART_KEY_UP);

    /* Out of the list, past the disabled button. */
    key(CART_KEY_UP);
    assert(on("AA") || on("CC"));
    key(CART_KEY_LEFT);
    assert(on("AA"));
    key(CART_KEY_RIGHT);
    assert(on("CC"));
    key(CART_KEY_RIGHT);
    key(CART_KEY_UP);
    assert(on("CC"));
    key(CART_KEY_SELECT);
    expect(CART_UI_EV_CLICK, 6u, 0);
    begin(); /* disabled for a moment: the focus stays */
    cart_ui_put_value(&w, 6u, CART_UI_PROP_ENABLED, 0u);
    assert(send() == CART_OK && on("CC"));
    key(CART_KEY_SELECT);
    none();

    /* A card takes the focus and gives it back. */
    begin();
    cart_ui_put_create(&w, 30u, CART_UI_MODAL_CARD, 1u);
    cart_ui_put_create(&w, 31u, CART_UI_TEXT, 30u);
    text(31u, CART_UI_PROP_TEXT, "why");
    cart_ui_put_create(&w, 32u, CART_UI_SWITCH_ROW, 30u);
    text(32u, CART_UI_PROP_TEXT, "SW");
    cart_ui_put_create(&w, 33u, CART_UI_PILL_GROUP, 30u);
    text(33u, CART_UI_PROP_TEXT, "PP");
    text(33u, CART_UI_PROP_OPTIONS, "1\n2");
    assert(send() == CART_OK && on("SW"));
    key(CART_KEY_UP);
    assert(on("SW"));
    key(CART_KEY_SELECT);
    expect(CART_UI_EV_TOGGLE_CHANGED, 32u, 1);
    key(CART_KEY_DOWN);
    assert(on("PP"));
    key(CART_KEY_SELECT);
    expect(CART_UI_EV_PILL_SELECTED, 33u, 1);
    key(CART_KEY_SELECT);
    expect(CART_UI_EV_PILL_SELECTED, 33u, 0);
    begin();
    cart_ui_put_remove(&w, 30u);
    assert(send() == CART_OK && on("CC"));

    /* Gone for good: the list again. A finger takes the focus along. */
    begin();
    cart_ui_put_remove(&w, 3u);
    assert(send() == CART_OK && on("item-0."));
    (void)hl_settle(&env);
    seen = hl_probe_count(&probe, CART_EV_UI);
    tap_text("item-3.");
    expect(CART_UI_EV_CLICK, 1003u, 0);
    assert(on("item-3."));
    begin();
    cart_ui_put_value(&w, 2u, CART_UI_PROP_ITEM_COUNT, 2u);
    assert(send() == CART_OK && on("item-1."));
    finish();
}

/* Not for the focus: no keys on this device, a canvas, nothing to press, the
 * host's own notice. */
static void tile(uint32_t i, const char *name, const char *icon)
{
    cart_ui_put_create(&w, 1000u + i, CART_UI_ROW_BTN, 2u);
    cart_ui_put_value(&w, 1000u + i, CART_UI_PROP_ITEM_INDEX, i);
    text(1000u + i, CART_UI_PROP_TEXT, name);
    text(1000u + i, CART_UI_PROP_ICON, icon);
}

static void tiles_tree(uint32_t count)
{
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_LIST_VIEW, 1u);
    cart_ui_put_value(&w, 2u, CART_UI_PROP_STYLE, 1u);
    cart_ui_put_value(&w, 2u, CART_UI_PROP_ITEM_COUNT, count);
    assert(send() == CART_OK);
}

/* 480 x 800 has room for three beside each other, 240 x 135 for three in all. */
static void test_tiles(void)
{
    boot(CART_PIX_L8);
    seen = 0u;
    tiles_tree(4u);
    cart_ui_event_t e = next();
    assert(e.kind == CART_UI_EV_LIST_REQUEST_RANGE && e.start == 0u && e.count == 4u);
    begin();
    tile(0u, "Aa.", "full");
    tile(1u, "Bb.", "half");
    tile(2u, "阅读.", "none");
    tile(3u, "Dd.", "");
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    int32_t x[4], y[4];
    static const char *const names[] = {"Aa.", "Bb.", "阅读.", "Dd."};
    for (uint32_t i = 0u; i < 4u; ++i) assert(cart_ui_lvgl_find(ui, names[i], &x[i], &y[i]));
    assert(x[0] < x[1] && x[1] < x[2] && x[3] == x[0]);
    assert(y[0] == y[1] && y[1] == y[2] && y[3] > y[0] + 128);
    /* The middle of the icon: 128 high, above the name. */
    assert(cart_soft_panel_grey(&panel, (uint32_t)x[0] + 20u, (uint32_t)y[0] - 80u) == 0u);
    assert(cart_soft_panel_grey(&panel, (uint32_t)x[1] + 20u, (uint32_t)y[1] - 80u) == 0x77u);
    assert(cart_soft_panel_grey(&panel, (uint32_t)x[2] + 40u, (uint32_t)y[2] - 80u) == 255u);
    assert(cart_ui_lvgl_find(ui, "D", NULL, NULL));
    tap(x[1], y[1] - 80);
    expect(CART_UI_EV_CLICK, 1001u, 0);
    tap_text("Dd.");
    expect(CART_UI_EV_CLICK, 1003u, 0);

    /* Rows or tiles, decided before there are any. */
    begin();
    cart_ui_put_value(&w, 2u, CART_UI_PROP_STYLE, 0u);
    assert(send() == CART_ERR_INVALID);
    begin();
    cart_ui_put_value(&w, 2u, CART_UI_PROP_STYLE, 2u);
    assert(send() == CART_ERR_INVALID);
    begin();
    text(1000u, CART_UI_PROP_ICON, "none"); /* may change and go */
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    assert(cart_soft_panel_grey(&panel, (uint32_t)x[0] + 40u, (uint32_t)y[0] - 80u) == 255u);
    finish();

    /* By keys, one line to a page. */
    boot_small();
    seen = 0u;
    tiles_tree(5u);
    e = next();
    assert(e.start == 0u && e.count == 3u);
    begin();
    tile(0u, "Aa.", "full");
    tile(1u, "Bb.", "full");
    tile(2u, "Cc.", "none");
    assert(send() == CART_OK && on("Aa."));
    (void)cart_ui_lvgl_tick(ui);
    assert(cart_ui_lvgl_find(ui, "Aa.", &x[0], &y[0]) && cart_ui_lvgl_find(ui, "Bb.", &x[1], &y[1]));
    assert(cart_soft_panel_grey(&panel, (uint32_t)x[0], (uint32_t)y[0] - 40u) == 255u); /* in reverse */
    assert(cart_soft_panel_grey(&panel, (uint32_t)x[1], (uint32_t)y[1] - 40u) == 0u);
    assert(!cart_ui_lvgl_key(ui, CART_KEY_LEFT) || on("Aa."));
    key(CART_KEY_RIGHT);
    assert(on("Bb."));
    key(CART_KEY_RIGHT);
    key(CART_KEY_SELECT);
    expect(CART_UI_EV_CLICK, 1002u, 0);
    key(CART_KEY_RIGHT); /* over to the next page */
    e = next();
    assert(e.start == 3u && e.count == 2u);
    begin();
    tile(3u, "Dd.", "half");
    tile(4u, "Ee.", "half");
    assert(send() == CART_OK && on("Dd."));
    key(CART_KEY_UP); /* the line above is the page before */
    (void)next();
    assert(on("Aa."));
    key(CART_KEY_RIGHT);
    key(CART_KEY_RIGHT);
    key(CART_KEY_DOWN);
    (void)next();
    assert(on("Ee.")); /* nothing below the third but the end of a shorter line */
    finish();
}

static void test_keys_elsewhere(void)
{
    boot(CART_PIX_L8);
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_ROW_BTN, 1u);
    assert(send() == CART_OK && !cart_ui_lvgl_key(ui, CART_KEY_SELECT) && !on(""));
    finish();

    boot_small();
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    assert(send() == CART_OK && !cart_ui_lvgl_key(ui, CART_KEY_DOWN));
    begin();
    cart_ui_put_create(&w, 2u, CART_UI_ROW_BTN, 1u);
    text(2u, CART_UI_PROP_TEXT, "AA");
    assert(send() == CART_OK && on("AA"));
    assert(!cart_ui_lvgl_key(ui, CART_KEY_MENU) && !cart_ui_lvgl_key(ui, CART_KEY_BACK));
    cart_ui_lvgl_notice(ui, "T", "t");
    assert(!cart_ui_lvgl_key(ui, CART_KEY_SELECT));
    cart_ui_lvgl_notice(ui, NULL, NULL);
    assert(cart_ui_lvgl_key(ui, CART_KEY_DOWN));
    finish();

    boot_small();
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_CANVAS, 1u);
    cart_ui_put_create(&w, 3u, CART_UI_ROW_BTN, 1u);
    assert(send() == CART_OK && !cart_ui_lvgl_key(ui, CART_KEY_DOWN) && cart_ui_lvgl_turn(ui, 1));
    begin(); /* a menu over it works by keys */
    cart_ui_put_create(&w, 4u, CART_UI_BOTTOM_SHEET, 1u);
    cart_ui_put_create(&w, 5u, CART_UI_ROW_BTN, 4u);
    text(5u, CART_UI_PROP_TEXT, "AA");
    assert(send() == CART_OK && on("AA") && cart_ui_lvgl_key(ui, CART_KEY_SELECT));
    finish();
}

static void expect_key(uint32_t k)
{
    static uint32_t keys;
    if (k == 0u) { /* another host */
        keys = 0u;
        return;
    }
    (void)hl_settle(&env);
    const hl_report_t *r = hl_probe_find(&probe, CART_EV_KEY, keys++);
    uint32_t got = 0u;
    assert(r);
    memcpy(&got, r->data, 4u);
    assert(got == k && hl_probe_count(&probe, CART_EV_KEY) == keys);
}

static uint64_t region(uint32_t y0, uint32_t y1)
{
    uint64_t h = 1469598103934665603u;
    for (uint32_t y = y0; y < y1; ++y) {
        for (uint32_t x = 0u; x < 240u; ++x) h = (h ^ cart_soft_panel_grey(&panel, x, y)) * 1099511628211u;
    }
    return h;
}

/* Screen 1 > List 2 of rows 20..; Bar 3 > 4 (empty), 5 is UP, 6 SELECT, 7 a click,
 * 8 is BACK; Column 9 (hidden) > Steps 10 and 11 */
static void test_soft_keys(void)
{
    boot_small();
    seen = 0u;
    expect_key(0u);
    assert(!cart_ui_lvgl_soft_key(ui, 0u));
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_LIST_VIEW, 1u);
    for (uint32_t i = 0u; i < 9u; ++i) {
        const char name[] = {(char)('a' + i), '.', '\0'};
        cart_ui_put_create(&w, 20u + i, CART_UI_ROW_BTN, 2u);
        text(20u + i, CART_UI_PROP_TEXT, name);
    }
    cart_ui_put_create(&w, 9u, CART_UI_COLUMN, 1u);
    cart_ui_put_value(&w, 9u, CART_UI_PROP_VISIBLE, 0u);
    cart_ui_put_create(&w, 10u, CART_UI_STEP_ROW, 9u);
    text(10u, CART_UI_PROP_TEXT, "light");
    cart_ui_put_create(&w, 11u, CART_UI_STEP_ROW, 9u);
    text(11u, CART_UI_PROP_TEXT, "sound");
    cart_ui_put_create(&w, 3u, CART_UI_KEY_BAR, 1u);
    static const char *const names[] = {"", "up", "go", "more", "back"};
    static const uint32_t stands[] = {0u, CART_KEY_UP, CART_KEY_SELECT, 0u, CART_KEY_BACK};
    for (uint32_t i = 0u; i < 5u; ++i) {
        cart_ui_put_create(&w, 4u + i, CART_UI_ROW_BTN, 3u);
        text(4u + i, CART_UI_PROP_TEXT, names[i]);
        cart_ui_put_value(&w, 4u + i, CART_UI_PROP_KEY, stands[i]);
    }
    assert(send() == CART_OK && on("a."));
    int32_t x = 0, y = 0;
    assert(!cart_ui_lvgl_find(ui, "3", NULL, NULL) && cart_ui_lvgl_find(ui, "7", &x, &y));
    assert(x > 192 && y > 115); /* above its key */

    key(CART_KEY_DOWN);
    key(CART_KEY_DOWN);
    assert(cart_ui_lvgl_soft_key(ui, 1u) && on("b."));
    assert(cart_ui_lvgl_soft_key(ui, 2u));
    expect(CART_UI_EV_CLICK, 21u, 0);
    assert(cart_ui_lvgl_soft_key(ui, 3u));
    expect(CART_UI_EV_CLICK, 7u, 0);
    assert(cart_ui_lvgl_soft_key(ui, 4u));
    expect_key(CART_KEY_BACK);
    assert(cart_ui_lvgl_soft_key(ui, 0u)); /* nothing there */
    none();
    tap_text("up"); /* a finger does the same and leaves the focus alone */
    assert(on("a."));
    none();
    for (uint32_t i = 0u; i < 20u; ++i) key(CART_KEY_DOWN);
    assert(on("i.")); /* never onto the bar */

    /* Another page, and back to the same item. */
    begin();
    cart_ui_put_value(&w, 2u, CART_UI_PROP_VISIBLE, 0u);
    cart_ui_put_value(&w, 9u, CART_UI_PROP_VISIBLE, 1u);
    assert(send() == CART_OK && on("light"));
    key(CART_KEY_RIGHT);
    expect(CART_UI_EV_STEP, 10u, 1);
    key(CART_KEY_DOWN);
    key(CART_KEY_LEFT);
    expect(CART_UI_EV_STEP, 11u, -1);
    key(CART_KEY_SELECT);
    expect(CART_UI_EV_CLICK, 11u, 0);
    (void)cart_ui_lvgl_tick(ui);
    assert(cart_ui_lvgl_find(ui, "light", &x, &y));
    tap(x, y); /* the title is no button */
    none();
    begin();
    text(10u, CART_UI_PROP_DETAIL, "50%");
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    int32_t middle = 0;
    assert(cart_ui_lvgl_find(ui, "50%", &middle, &y) && middle > 150);
    tap(middle - 30, y);
    expect(CART_UI_EV_STEP, 10u, -1);
    tap(middle + 30, y);
    expect(CART_UI_EV_STEP, 10u, 1);
    tap(middle - 6, y); /* on the value the nearer one counts */
    expect(CART_UI_EV_STEP, 10u, -1);
    begin(); /* the buttons stay where they are */
    text(10u, CART_UI_PROP_DETAIL, "5%");
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    int32_t again = 0;
    assert(cart_ui_lvgl_find(ui, "5%", &again, NULL) && LV_ABS(again - middle) <= 1);
    begin();
    cart_ui_put_value(&w, 10u, CART_UI_PROP_ENABLED, 0u);
    assert(send() == CART_OK);
    key(CART_KEY_LEFT);
    none();
    begin();
    cart_ui_put_value(&w, 9u, CART_UI_PROP_VISIBLE, 0u);
    cart_ui_put_value(&w, 2u, CART_UI_PROP_VISIBLE, 1u);
    assert(send() == CART_OK && on("i."));

    /* To a card only what moves the focus or presses, and nothing through through the host's notice. */
    begin();
    cart_ui_put_create(&w, 40u, CART_UI_MODAL_CARD, 1u);
    cart_ui_put_create(&w, 41u, CART_UI_ROW_BTN, 40u);
    text(41u, CART_UI_PROP_TEXT, "fine");
    assert(send() == CART_OK && !cart_ui_lvgl_soft_key(ui, 3u) && !cart_ui_lvgl_soft_key(ui, 4u));
    assert(on("fine") && cart_ui_lvgl_soft_key(ui, 2u));
    expect(CART_UI_EV_CLICK, 41u, 0);
    begin();
    cart_ui_put_remove(&w, 40u);
    assert(send() == CART_OK);
    cart_ui_lvgl_notice(ui, "T", "t");
    assert(!cart_ui_lvgl_soft_key(ui, 3u));
    cart_ui_lvgl_notice(ui, NULL, NULL);
    none();
    finish();
}

static void pass(uint32_t ms)
{
    for (uint32_t i = 0u; i < ms; i += 10u) {
        env.now_us += 10000u;
        (void)cart_ui_lvgl_tick(ui);
    }
}

/* Title 2 above a picture 3 that takes the rest. */
static void test_visual(void)
{
    boot_small();
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_TOP_BAR, 1u);
    text(2u, CART_UI_PROP_TEXT, "title");
    cart_ui_put_create(&w, 3u, CART_UI_VISUAL, 1u);
    assert(send() == CART_OK);
    sounding = false;
    pass(500u);
    const uint64_t rest = region(20u, 135u), title = region(0u, 15u);
    pass(500u);
    assert(region(20u, 135u) == rest);

    /* A tone of 1 kHz: the tallest bar is in the middle, nothing at the left. */
    sounding = true;
    pass(1000u);
    assert(cart_ui_lvgl_tick(ui) <= 40u);
    uint32_t tallest = 0u, where = 0u;
    for (uint32_t x = 0u; x < 240u; ++x) {
        uint32_t lit = 0u;
        for (uint32_t y = 20u; y < 110u; ++y) lit += cart_soft_panel_grey(&panel, x, y) > 100u;
        if (lit > tallest) {
            tallest = lit;
            where = x;
        }
    }
    assert(tallest > 60u && where > 110u && where < 145u);
    assert(cart_soft_panel_grey(&panel, 10u, 60u) == 0u && region(0u, 15u) == title);

    const uint64_t bars = region(20u, 135u);
    begin();
    cart_ui_put_value(&w, 3u, CART_UI_PROP_VALUE, 1u);
    assert(send() == CART_OK);
    pass(100u);
    const uint64_t wave = region(20u, 135u);
    assert(wave != bars && wave != rest);

    /* In the dark nothing is drawn; then at once what there is. */
    cart_ui_lvgl_sleep(ui, true);
    begin();
    text(2u, CART_UI_PROP_TEXT, "other");
    assert(send() == CART_OK);
    const uint32_t frames = panel.frames;
    pass(1000u);
    assert(panel.frames == frames && region(0u, 15u) == title);
    cart_ui_lvgl_sleep(ui, false);
    (void)cart_ui_lvgl_tick(ui);
    assert(region(0u, 15u) != title);

    /* After something else was on the panel. */
    const uint64_t before = region(0u, 15u);
    memset(panel.pixels, 0, (size_t)panel.stride * panel.height);
    cart_ui_lvgl_redraw(ui, CART_REFRESH_FULL);
    (void)cart_ui_lvgl_tick(ui);
    assert(region(0u, 15u) == before);

    /* The host's level goes away by itself, and leaves the picture alone. */
    const uint64_t other = region(0u, 15u);
    cart_ui_lvgl_level(ui, "volume", 40u);
    (void)cart_ui_lvgl_tick(ui);
    assert(cart_ui_lvgl_find(ui, "40%", NULL, NULL) && region(0u, 15u) != other);
    cart_ui_lvgl_level(ui, "volume", 50u);
    pass(1000u);
    assert(cart_ui_lvgl_find(ui, "50%", NULL, NULL));
    pass(300u);
    assert(!cart_ui_lvgl_find(ui, "50%", NULL, NULL) && region(0u, 15u) == other);

    /* Silence: it fades and comes to rest. */
    sounding = false;
    pass(4000u);
    const uint64_t quiet = region(20u, 135u);
    pass(1000u);
    assert(region(20u, 135u) == quiet && cart_ui_lvgl_tick(ui) > 40u);
    finish();
}

static uint32_t greys(void)
{
    uint32_t n = 0u;
    for (size_t i = 0u; i < panel.stride * panel.height; ++i) n += panel.pixels[i] != 0u && panel.pixels[i] != 255u;
    return n;
}

/* On paper whatever the interface draws is black or white: pressed, off or behind a card. */
static void test_two_tones(void)
{
    uint32_t left[2];
    for (uint32_t pass = 0u; pass < 2u; ++pass) {
        two_tone = pass == 1u;
        boot(CART_PIX_L8);
        seen = 0u;
        begin();
        cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
        cart_ui_put_create(&w, 2u, CART_UI_ROW_BTN, 1u);
        text(2u, CART_UI_PROP_TEXT, "row");
        text(2u, CART_UI_PROP_DETAIL, "detail");
        cart_ui_put_create(&w, 3u, CART_UI_ROW_BTN, 1u);
        text(3u, CART_UI_PROP_TEXT, "off");
        cart_ui_put_value(&w, 3u, CART_UI_PROP_ENABLED, 0u);
        assert(send() == CART_OK);
        (void)cart_ui_lvgl_tick(ui);
        left[pass] = greys();
        int32_t x = 0, y = 0;
        assert(cart_ui_lvgl_find(ui, "row", &x, &y));
        cart_ui_lvgl_pointer(ui, x, y, true);
        (void)cart_ui_lvgl_tick(ui);
        left[pass] += greys();
        cart_ui_lvgl_pointer(ui, x, y, false);
        expect(CART_UI_EV_CLICK, 2u, 0);
        begin();
        cart_ui_put_create(&w, 4u, CART_UI_MODAL_CARD, 1u);
        text(4u, CART_UI_PROP_TEXT, "card");
        assert(send() == CART_OK);
        (void)cart_ui_lvgl_tick(ui);
        left[pass] += greys();
        finish();
    }
    two_tone = false;
    assert(left[0] != 0u && left[1] == 0u);
}

static uint32_t grey_at(int32_t x, int32_t y) { return cart_soft_panel_grey(&panel, (uint32_t)x, (uint32_t)y); }

/* A light picture below a sheet goes white and not black, and comes back. */
static void test_light_below_sheet(void)
{
    two_tone = true;
    boot(CART_PIX_L8);
    canvas_tree();
    static uint8_t light[W * H];
    memset(light, 0xDD, sizeof(light));
    static cart_surface_desc_t page = {.width = W, .height = H, .stride = W, .fmt = CART_PIX_L8, .pixels = light,
                                       .pixel_bytes = sizeof(light)};
    assert(show(cart_handle_create(env.host, CART_TYPE_SURFACE, CART_SCOPE_APP, &page, NULL, NULL)) == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    assert(grey_at(W / 2, H / 2) == 0xDDu);
    begin();
    cart_ui_put_create(&w, 4u, CART_UI_BOTTOM_SHEET, 1u);
    text(4u, CART_UI_PROP_TEXT, "sheet");
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    uint32_t dark = 0u;
    for (uint32_t i = 0u; i < W; ++i) dark += grey_at((int32_t)i, H / 3) == 0u;
    assert(dark == 0u && greys() == 0u);
    begin();
    cart_ui_put_remove(&w, 4u);
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    assert(grey_at(W / 2, H / 2) == 0xDDu);
    finish();
    two_tone = false;
}

/* 9 mm are 78 of these pixels. Whatever is pressed turns black under the finger, and
 * of a row of steps only the button. */
static void test_fingers(void)
{
    enum { MM9 = 78 };
    boot(CART_PIX_L8);
    seen = 0u;
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    static const cart_ui_kind_t kinds[] = {CART_UI_ROW_BTN, CART_UI_SWITCH_ROW, CART_UI_PILL_GROUP, CART_UI_STEP_ROW};
    for (uint32_t i = 0u; i < 4u; ++i) {
        const char name[] = {(char)('A' + i), '.', '\0'};
        cart_ui_put_create(&w, 2u + i, kinds[i], 1u);
        text(2u + i, CART_UI_PROP_TEXT, name);
    }
    text(4u, CART_UI_PROP_OPTIONS, "p1\np2");
    text(5u, CART_UI_PROP_DETAIL, "50%");
    cart_ui_put_create(&w, 6u, CART_UI_TOP_BAR, 1u);
    cart_ui_put_create(&w, 7u, CART_UI_ROW_BTN, 6u);
    text(7u, CART_UI_PROP_TEXT, "T.");
    cart_ui_put_create(&w, 8u, CART_UI_KEY_BAR, 1u);
    cart_ui_put_create(&w, 9u, CART_UI_ROW_BTN, 8u);
    text(9u, CART_UI_PROP_TEXT, "K.");
    cart_ui_put_create(&w, 10u, CART_UI_LIST_VIEW, 1u);
    for (uint32_t i = 0u; i < 2u; ++i) {
        cart_ui_put_create(&w, 11u + i, CART_UI_ROW_BTN, 10u);
        text(11u + i, CART_UI_PROP_TEXT, i == 0u ? "L0." : "L1.");
    }
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    static const uint32_t pressed[] = {2u, 3u, 4u, 5u, 7u, 9u, 11u, 12u};
    for (uint32_t i = 0u; i < 8u; ++i) {
        uint16_t pw = 0u, ph = 0u;
        assert(size_of(pressed[i], &pw, &ph) == CART_OK && ph >= MM9 && pw >= MM9);
    }
    static const char *const names[] = {"A.", "B.", "p1", "p2", "T.", "K.", "L0."};
    int32_t x = 0, y = 0;
    for (uint32_t i = 0u; i < 7u; ++i) {
        assert(cart_ui_lvgl_find(ui, names[i], &x, &y));
        y += 30; /* beside the letters, 9 mm are 39 to each side */
        const uint32_t before = grey_at(x, y);
        assert(before != 0u || i == 2u); /* the pill chosen */
        cart_ui_lvgl_pointer(ui, x, y, true);
        (void)cart_ui_lvgl_tick(ui);
        assert(grey_at(x, y) == 0u);
        cart_ui_lvgl_pointer(ui, x, y + 60, true); /* off again, nothing happens */
        (void)cart_ui_lvgl_tick(ui);
        assert(grey_at(x, y) == before);
        cart_ui_lvgl_pointer(ui, x, y + 60, false);
        none();
    }
    assert(cart_ui_lvgl_find(ui, "K.", &x, &y)); /* without a word there is no frame either */
    x += 60;
    while (y > 0 && grey_at(x, y) != 0u) --y;
    assert(y > 0);
    for (uint32_t word = 0u; word < 2u; ++word) {
        begin();
        text(9u, CART_UI_PROP_TEXT, word == 0u ? "" : "K.");
        assert(send() == CART_OK);
        (void)cart_ui_lvgl_tick(ui);
        assert((grey_at(x, y) == 0u) == (word != 0u));
    }
    assert(cart_ui_lvgl_find(ui, "50%", &x, &y));
    for (int32_t way = -1; way <= 1; way += 2) {
        int32_t at = x; /* to the frame of the button, and into it */
        while (grey_at(at, y + 30) != 0u) at += way;
        at += 8 * way;
        assert(grey_at(at, y + 30) == 255u);
        cart_ui_lvgl_pointer(ui, at + 30 * way, y, true);
        (void)cart_ui_lvgl_tick(ui);
        assert(grey_at(at, y + 30) == 0u && grey_at(2 * x - at, y + 30) == 255u && grey_at(x, y + 30) == 255u);
        cart_ui_lvgl_pointer(ui, at + 30 * way, y, false);
        (void)cart_ui_lvgl_tick(ui);
        assert(grey_at(at, y + 30) == 255u);
        expect(CART_UI_EV_STEP, 5u, way);
    }
    finish();
}

static cart_ui_metrics_t metrics(void)
{
    uint8_t resp[CART_UI_METRICS_SIZE];
    size_t len = sizeof(resp);
    cart_ui_metrics_t m;
    const cart_mem_account_t account = {cart_host_app_gen(env.host), ui_id, CART_MEM_APP};
    assert(svc.call_sync(svc.ctx, env.host, account, CART_UI_OP_GET_METRICS, NULL, 0u, resp, &len) == CART_OK &&
           cart_ui_metrics_decode(resp, len, &m));
    return m;
}

/* want: 0, 1, or -1 to ask. Returns the answer, or the error. */
static int full(int want)
{
    uint8_t req[4], resp[4];
    size_t len = sizeof(resp);
    cart_wr_t q = cart_wr_init(req, sizeof(req));
    if (want >= 0) cart_wr_u32(&q, (uint32_t)want);
    const cart_mem_account_t account = {cart_host_app_gen(env.host), ui_id, CART_MEM_APP};
    const cart_err_t err = svc.call_sync(svc.ctx, env.host, account, CART_UI_OP_FULL_SCREEN, req, q.len, resp, &len);
    bool on = false;
    if (err != CART_OK) return (int)err;
    assert(cart_ui_full_decode(resp, len, &on));
    return on ? 1 : 0;
}

static uint32_t canvas_height(void)
{
    uint16_t cw = 0u, ch = 0u;
    assert(size_of(2u, &cw, &ch) == CART_OK && cw == W && metrics().height == ch);
    return ch;
}

static void full_tree(uint32_t mode)
{
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_value(&w, 1u, CART_UI_PROP_FULL_SCREEN, mode);
    cart_ui_put_create(&w, 2u, CART_UI_CANVAS, 1u);
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
}

static void set_full(uint32_t mode)
{
    begin();
    cart_ui_put_value(&w, 1u, CART_UI_PROP_FULL_SCREEN, mode);
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
}

static void test_status_bar(void)
{
    status_bar = true;
    kept = -1;
    saves = 0u;
    boot(CART_PIX_L8);
    seen = 0u;
    const uint32_t less = metrics().height;
    const int32_t high = H - (int32_t)less;
    assert(high > 15 && high < 60 && (metrics().caps & CART_UI_CAP_STATUS_BAR) != 0u);
    canvas_tree();
    assert(canvas_height() == less && full(-1) == 0);
    none(); /* it has known no other size */
    int32_t y = 0;
    assert(!cart_ui_lvgl_find(ui, ":", NULL, NULL));
    cart_ui_lvgl_battery(ui, 63u, "USB");
    cart_ui_lvgl_clock(ui, 9 * 60 + 5);
    cart_ui_lvgl_playing(ui, "song");
    assert(cart_ui_lvgl_find(ui, "63%", NULL, &y) && y < high && cart_ui_lvgl_find(ui, "09:05", NULL, &y) && y < high &&
           cart_ui_lvgl_find(ui, "song", NULL, &y) && y < high);
    (void)cart_ui_lvgl_tick(ui);
    const uint32_t frames = panel.frames;
    cart_ui_lvgl_clock(ui, 9 * 60 + 5);
    cart_ui_lvgl_playing(ui, "song");
    cart_ui_lvgl_network(ui, CART_UI_LVGL_NO_RADIO);
    (void)cart_ui_lvgl_tick(ui);
    assert(panel.frames == frames);
    for (uint32_t i = CART_UI_LVGL_OFFLINE; i <= CART_UI_LVGL_ONLINE; ++i) {
        cart_ui_lvgl_network(ui, (cart_ui_lvgl_network_t)i);
        (void)cart_ui_lvgl_tick(ui);
        cart_ui_lvgl_network(ui, (cart_ui_lvgl_network_t)i);
        (void)cart_ui_lvgl_tick(ui);
        assert(panel.frames == frames + i);
    }
    cart_ui_lvgl_clock(ui, -1);
    cart_ui_lvgl_playing(ui, NULL);
    (void)cart_ui_lvgl_tick(ui);
    assert(!cart_ui_lvgl_find(ui, ":", NULL, NULL) && !cart_ui_lvgl_find(ui, "song", NULL, NULL));
    tap(W / 2, high / 2);
    none();

    /* As the application has it, then as the person wants it. */
    set_full(CART_UI_FULL_LATER);
    none();
    set_full(CART_UI_FULL_FIRST);
    expect(CART_UI_EV_RESIZED, 1u, 0);
    assert(canvas_height() == H && full(-1) == 1 && !cart_ui_lvgl_find(ui, "63%", NULL, NULL));
    begin();
    cart_ui_put_create(&w, 20u, CART_UI_BOTTOM_SHEET, 1u);
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    assert(cart_ui_lvgl_find(ui, "63%", NULL, NULL) && canvas_height() == H);
    none();
    assert(full(0) == 0 && canvas_height() == less && kept == 0 && saves == 1u); /* from its menu */
    expect(CART_UI_EV_RESIZED, 1u, 0);
    begin();
    cart_ui_put_remove(&w, 20u);
    assert(send() == CART_OK && full(0) == 0 && saves == 1u);
    (void)cart_ui_lvgl_tick(ui);
    assert(cart_ui_lvgl_find(ui, "63%", NULL, NULL));
    none();
    set_full(CART_UI_FULL_NEVER);
    assert(full(1) == 0 && canvas_height() == less && kept == 1);
    none();
    set_full(CART_UI_FULL_LATER);
    expect(CART_UI_EV_RESIZED, 1u, 0);
    assert(canvas_height() == H && full(2) == (int)CART_ERR_INVALID && full(0) == 0);
    expect(CART_UI_EV_RESIZED, 1u, 0);

    /* No room in the queue: told later. */
    const cart_event_t noise = {.type = CART_EV_KEY, .target_app_gen = cart_host_app_gen(env.host), .arg0 = 1u};
    while (cart_post_event(env.host, &noise) == CART_OK) {}
    assert(full(1) == 1 && full(0) == 0 && cart_ui_lvgl_tick(ui) <= 10u);
    none();
    (void)cart_ui_lvgl_tick(ui);
    expect(CART_UI_EV_RESIZED, 1u, 0);
    none();

    /* Another application starts out on its own. */
    hl_post(&env, CART_EV_KEY, ECHO_LAUNCH_B, 0);
    (void)hl_settle(&env);
    full_tree(CART_UI_FULL_FIRST);
    assert(canvas_height() == H);
    none();
    finish();

    boot(CART_PIX_L8); /* kept since last time */
    seen = 0u;
    full_tree(CART_UI_FULL_FIRST);
    assert(kept == 0 && canvas_height() == less && full(-1) == 0);
    none();
    finish();

    status_bar = false;
    boot(CART_PIX_L8);
    assert(metrics().height == H && (metrics().caps & CART_UI_CAP_STATUS_BAR) == 0u);
    assert(full(-1) == (int)CART_ERR_INVALID);
    canvas_tree();
    begin();
    cart_ui_put_value(&w, 1u, CART_UI_PROP_FULL_SCREEN, CART_UI_FULL_FIRST);
    assert(send() == CART_ERR_INVALID);
    finish();
}

static bool in(const char *scene) { return strcmp(cart_ui_lvgl_scene(ui), scene) == 0; }

static cart_err_t name_scene(uint32_t node, const char *scene)
{
    begin();
    cart_ui_put_text(&w, node, CART_UI_PROP_SCENE, scene, strlen(scene));
    return send();
}

static void test_scene(void)
{
    boot(CART_PIX_L8);
    assert(in(""));
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_CANVAS, 1u);
    assert(send() == CART_OK && in(""));
    assert(name_scene(1u, "reading") == CART_OK && in("reading"));

    /* All or nothing. */
    begin();
    cart_ui_put_text(&w, 1u, CART_UI_PROP_SCENE, "playing", 7u);
    cart_ui_put_text(&w, 2u, CART_UI_PROP_SCENE, "playing", 7u);
    assert(send() == CART_ERR_INVALID && in("reading"));
    assert(name_scene(1u, "0123456789abcdef") == CART_ERR_INVALID && in("reading"));
    assert(name_scene(1u, "0123456789abcde") == CART_OK && in("0123456789abcde"));
    assert(name_scene(1u, "") == CART_OK && in(""));

    /* Nothing may lie over it, wherever that is. */
    assert(name_scene(1u, "reading") == CART_OK);
    for (uint32_t style = 0u; style < 4u; ++style) {
        begin();
        cart_ui_put_create(&w, 3u, style < 3u ? CART_UI_BOTTOM_SHEET : CART_UI_MODAL_CARD, 1u);
        if (style != 0u && style < 3u) cart_ui_put_value(&w, 3u, CART_UI_PROP_STYLE, style);
        assert(send() == CART_OK && in(""));
        begin();
        cart_ui_put_value(&w, 3u, CART_UI_PROP_VISIBLE, 0u);
        assert(send() == CART_OK && in("reading"));
        begin();
        cart_ui_put_remove(&w, 3u);
        assert(send() == CART_OK && in("reading"));
    }
    cart_ui_lvgl_notice(ui, "x", "y");
    assert(in(""));
    cart_ui_lvgl_notice(ui, NULL, NULL);
    assert(in("reading"));

    /* What took its place means nothing, and may still be said. */
    begin();
    cart_ui_put_value(&w, 1u, CART_UI_PROP_PAGE_KEYS, 1u);
    assert(send() == CART_OK && in("reading"));

    begin();
    cart_ui_put_value(&w, 1u, CART_UI_PROP_CLEAR_EVERY, 30u);
    assert(send() == CART_OK && cart_ui_lvgl_clear_every(ui) == 30u);
    begin();
    cart_ui_put_value(&w, 1u, CART_UI_PROP_CLEAR_EVERY, 256u);
    assert(send() == CART_ERR_INVALID && cart_ui_lvgl_clear_every(ui) == 30u);

    /* A new Screen has none, and neither has a new application. */
    begin();
    cart_ui_put_remove(&w, 1u);
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    assert(send() == CART_OK && in(""));
    assert(name_scene(1u, "reading") == CART_OK && in("reading"));
    hl_post(&env, CART_EV_KEY, ECHO_LAUNCH_B, 0);
    (void)hl_settle(&env);
    assert(in(""));
    finish();
}

static void expect_touch(cart_ui_touch_t what, int x, int y)
{
    const cart_ui_event_t e = next();
    assert(e.kind == CART_UI_EV_TOUCH && e.node_id == 4u && e.value == (int32_t)what && e.x == x && e.y == y);
}

/* A canvas that is told where the finger is, below a bar, and a panel over it. */
static void test_follow(void)
{
    boot(CART_PIX_L8);
    seen = 0u;
    canvas_tree();
    begin();
    cart_ui_put_remove(&w, 1u);
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_TOP_BAR, 1u);
    text(2u, CART_UI_PROP_TEXT, "Bar");
    cart_ui_put_create(&w, 4u, CART_UI_CANVAS, 1u);
    cart_ui_put_value(&w, 4u, CART_UI_PROP_TOUCH, 1u);
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    uint16_t cw = 0u, ch = 0u;
    assert(size_of(4u, &cw, &ch) == CART_OK);
    const int top = H - ch;
    assert(top > 20);
    /* A tap is a tap anywhere, a swipe is what it was. */
    tap(10, 400);
    expect_touch(CART_UI_TOUCH_TAP, 12, 399 - top);
    swipe(400, 400, 100, 400);
    expect(CART_UI_EV_SWIPE_PAGE, 4u, 1);
    none();
    /* Held, and from then on followed, be it ever so little. */
    cart_ui_lvgl_pointer(ui, 200, 300, true);
    pass(600u);
    expect_touch(CART_UI_TOUCH_HOLD, 200, 300 - top);
    cart_ui_lvgl_pointer(ui, 200, 300, true);
    none();
    cart_ui_lvgl_pointer(ui, 240, 340, true);
    cart_ui_lvgl_pointer(ui, 250, 350, true); /* only the latest counts */
    expect_touch(CART_UI_TOUCH_MOVE, 250, 350 - top);
    begin(); /* this finger began as it did */
    cart_ui_put_value(&w, 4u, CART_UI_PROP_TOUCH, 2u);
    assert(send() == CART_OK);
    cart_ui_lvgl_pointer(ui, 260, 2, true);
    cart_ui_lvgl_pointer(ui, 260, 2, false);
    expect_touch(CART_UI_TOUCH_MOVE, 260, 2 - top);
    expect_touch(CART_UI_TOUCH_UP, 260, 2 - top);
    none();
    /* From the first moment. */
    swipe(400, 400, 100, 400);
    expect_touch(CART_UI_TOUCH_DOWN, 400, 400 - top);
    expect_touch(CART_UI_TOUCH_MOVE, 100, 400 - top);
    expect_touch(CART_UI_TOUCH_UP, 100, 400 - top);
    tap(10, 400);
    expect_touch(CART_UI_TOUCH_DOWN, 10, 400 - top);
    expect_touch(CART_UI_TOUCH_UP, 12, 399 - top);
    cart_ui_lvgl_pointer(ui, 200, 300, true);
    pass(600u); /* no long press */
    cart_ui_lvgl_pointer(ui, 200, 300, false);
    expect_touch(CART_UI_TOUCH_DOWN, 200, 300 - top);
    expect_touch(CART_UI_TOUCH_UP, 200, 300 - top);
    none();
    /* A panel takes what it covers and leaves the rest. */
    for (uint32_t style = 1u; style <= 2u; ++style) {
        begin();
        cart_ui_put_create(&w, 20u, CART_UI_BOTTOM_SHEET, 1u);
        cart_ui_put_value(&w, 20u, CART_UI_PROP_STYLE, style);
        cart_ui_put_create(&w, 21u, CART_UI_ROW, 20u);
        cart_ui_put_create(&w, 22u, CART_UI_ROW_BTN, 21u);
        text(22u, CART_UI_PROP_TEXT, "Act");
        assert(send() == CART_OK);
        (void)cart_ui_lvgl_tick(ui);
        int32_t x = 0, y = 0;
        assert(cart_ui_lvgl_find(ui, "Act", &x, &y) && (style == 1u ? y > H - 100 : y < 100));
        tap_text("Act");
        expect(CART_UI_EV_CLICK, 22u, 0);
        tap(200, 400);
        expect_touch(CART_UI_TOUCH_DOWN, 200, 400 - top);
        expect_touch(CART_UI_TOUCH_UP, 202, 399 - top);
        tap(3, style == 1u ? H - 3 : 3); /* its edge */
        none();
        begin();
        cart_ui_put_remove(&w, 20u);
        assert(send() == CART_OK);
    }
    finish();
}

static cart_err_t get_text(uint32_t id, char *out, size_t cap)
{
    uint8_t req[4];
    cart_wr_t r = cart_wr_init(req, sizeof(req));
    cart_ui_size_req_encode(&r, id);
    size_t len = cap - 1u;
    const cart_mem_account_t account = {cart_host_app_gen(env.host), ui_id, CART_MEM_APP};
    const cart_err_t err = svc.call_sync(svc.ctx, env.host, account, CART_UI_OP_GET_TEXT, req, r.len,
                                         (uint8_t *)out, &len);
    out[err == CART_OK ? len : 0u] = '\0';
    return err;
}

static char written[CART_UI_TEXT_MAX + 1u];
static const char *now_written(void)
{
    assert(get_text(4u, written, sizeof(written)) == CART_OK);
    return written;
}

static void type(const char *keys)
{
    for (; *keys; ++keys) {
        const char one[2] = {*keys, '\0'};
        tap_text(one);
    }
}

static void test_input(void)
{
    boot(CART_PIX_L8);
    seen = 0u;
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_BOTTOM_SHEET, 1u);
    cart_ui_put_create(&w, 4u, CART_UI_TEXT_INPUT, 2u);
    text(4u, CART_UI_PROP_TEXT, "旧");
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    assert(strcmp(now_written(), "旧") == 0);
    /* Two syllables, one after the other, then the first choice with the space bar. */
    type("nihao");
    tap_text("你");
    tap_text("空格");
    assert(strcmp(now_written(), "旧你好") == 0);
    /* More than one page of choices. */
    type("yi");
    tap_text(">");
    tap_text(">");
    tap_text("<");
    tap_text("艺");
    tap_text("。");
    tap_text("换行");
    assert(strcmp(now_written(), "旧你好艺。\n") == 0);
    /* Not finished: as it stands. Taken back letter by letter, then the text. */
    type("nv");
    tap_text("删除");
    assert(strcmp(now_written(), "旧你好艺。\nn") == 0);
    for (uint32_t i = 0u; i < 4u; ++i) tap_text("删除");
    assert(strcmp(now_written(), "旧你好") == 0);
    /* Latin, capitals for one letter, and the signs. */
    tap_text("中文");
    tap_text("大写");
    tap_text("A");
    type("bc");
    tap_text("space");
    tap_text("符号");
    type("42");
    tap_text("字母");
    type("x");
    assert(strcmp(now_written(), "旧你好Abc 42x") == 0);
    /* Held, it goes on deleting. */
    int32_t x = 0, y = 0;
    assert(cart_ui_lvgl_find(ui, "删除", &x, &y));
    cart_ui_lvgl_pointer(ui, x, y, true);
    for (uint32_t i = 0u; i < 50u; ++i) pass(200u);
    cart_ui_lvgl_pointer(ui, x, y, false);
    assert(strcmp(now_written(), "") == 0);
    /* Lifted elsewhere, a key does nothing. */
    assert(cart_ui_lvgl_find(ui, "q", &x, &y));
    cart_ui_lvgl_pointer(ui, x, y, true);
    cart_ui_lvgl_pointer(ui, x + 200, y, true);
    cart_ui_lvgl_pointer(ui, x + 200, y, false);
    assert(strcmp(now_written(), "") == 0);
    /* Full, to the byte, with the cursor in the middle of it. */
    static char most[CART_UI_TEXT_MAX + 1u];
    memset(most, 'm', sizeof(most) - 1u);
    begin();
    text(4u, CART_UI_PROP_TEXT, most);
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    type("q");
    assert(strcmp(now_written(), most) == 0);
    char little[8];
    assert(get_text(4u, little, sizeof(little)) == CART_ERR_OVERFLOW);
    assert(get_text(2u, little, sizeof(little)) == CART_ERR_INVALID);
    assert(get_text(9u, little, sizeof(little)) == CART_ERR_NOT_FOUND);
    begin();
    text(4u, CART_UI_PROP_TEXT, "ab");
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    uint16_t iw = 0u, ih = 0u;
    assert(size_of(4u, &iw, &ih) == CART_OK && ih < 600u && ih > 5u * 78u);
    tap(11, H - ih + 4); /* before the first letter */
    type("q");
    assert(strcmp(now_written(), "qab") == 0);
    /* Plain: every sign of ASCII, and nothing that is not. */
    begin();
    cart_ui_put_value(&w, 4u, CART_UI_PROP_STYLE, 1u);
    text(4u, CART_UI_PROP_TEXT, "");
    assert(send() == CART_OK);
    (void)cart_ui_lvgl_tick(ui);
    type("nihao!?@#$%&*,.-_");
    tap_text("空格");
    tap_text("符号");
    type("0123456789;:()[]{}'/+=^|~`<>\\\"");
    assert(strcmp(now_written(), "nihao!?@#$%&*,.-_ 0123456789;:()[]{}'/+=^|~`<>\\\"") == 0);
    assert(!cart_ui_lvgl_find(ui, "换行", &x, &y) && !cart_ui_lvgl_find(ui, "英文", &x, &y));
    (void)cart_ui_lvgl_tick(ui);
    none();
    finish();

    boot_small(); /* nowhere to put the keys */
    begin();
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_TEXT_INPUT, 1u);
    assert(send() == CART_ERR_VERSION);
    finish();
}

int main(void)
{
    test_follow();
    test_input();
    test_scene();
    test_fingers();
    test_status_bar();
    test_two_tones();
    test_light_below_sheet();
    test_bar_estimates();
    test_soft_keys();
    test_visual();
    test_pixels();
    test_upload();
    test_lifetime();
    test_batches_are_atomic();
    test_quota();
    test_estimates(false);
    test_estimates(true);
    test_touch();
    test_list();
    test_order();
    test_keys();
    test_tiles();
    test_tile_estimates(false);
    test_tile_estimates(true);
    test_keys_elsewhere();
    return 0;
}
