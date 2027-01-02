/* ui.tree v1 on the wire: fixed bytes, every truncation, every bad field. */
#include "cart_ui_v1.h"
#include "golden.h"

static const uint8_t batch[] = {
    1, 0, 16, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0,                 /* CREATE 1 Screen */
    1, 0, 16, 0, 2, 0, 0, 0, 7, 0, 0, 0, 1, 0, 0, 0,                 /* CREATE 2 Text in 1 */
    2, 0, 16, 0, 2, 0, 0, 0, 1, 0, 3, 0, 0xE5, 0xAD, 0x97, 0,        /* TEXT "字" */
    2, 0, 16, 0, 2, 0, 0, 0, 10, 0, 4, 0, 1, 0, 0, 0,                /* VISIBLE 1 */
    4, 0, 16, 0, 2, 0, 0, 0, 1, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF,     /* MOVE to the end */
    3, 0, 8, 0, 2, 0, 0, 0,                                          /* REMOVE 2 */
    5, 0, 12, 0, 0, 0, 0, 0, 2, 0, 0, 0                              /* COMMIT quality */
};

static bool batch_ok(const uint8_t *buf, size_t len) { return cart_ui_batch_check(buf, len) == CART_OK; }

static void test_batch(void)
{
    uint8_t buf[128];
    cart_wr_t w = cart_wr_init(buf, sizeof(buf));
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_create(&w, 2u, CART_UI_TEXT, 1u);
    cart_ui_put_text(&w, 2u, CART_UI_PROP_TEXT, "字", 3u);
    cart_ui_put_value(&w, 2u, CART_UI_PROP_VISIBLE, 1u);
    cart_ui_put_move(&w, 2u, 1u, CART_UI_INDEX_END);
    cart_ui_put_remove(&w, 2u);
    cart_ui_put_commit(&w, CART_REFRESH_QUALITY);
    GOLDEN_ENCODED(w, batch);
    golden_cuts(batch, sizeof(batch), batch_ok);

    cart_rd_t r = cart_rd_init(batch, sizeof(batch));
    cart_ui_cmd_t c;
    assert(cart_ui_cmd_next(&r, &c) && c.op == CART_UI_CREATE && c.node_id == 1u &&
           c.kind == CART_UI_SCREEN && c.parent_id == 0u);
    assert(cart_ui_cmd_next(&r, &c) && c.node_id == 2u && c.parent_id == 1u);
    assert(cart_ui_cmd_next(&r, &c) && c.prop == CART_UI_PROP_TEXT && c.text_len == 3u &&
           memcmp(c.text, "字", 3u) == 0);
    assert(cart_ui_cmd_next(&r, &c) && c.prop == CART_UI_PROP_VISIBLE && c.value == 1u && !c.text);
    assert(cart_ui_cmd_next(&r, &c) && c.op == CART_UI_MOVE && c.index == CART_UI_INDEX_END);
    assert(cart_ui_cmd_next(&r, &c) && c.op == CART_UI_REMOVE);
    assert(cart_ui_cmd_next(&r, &c) && c.op == CART_UI_COMMIT && c.value == CART_REFRESH_QUALITY);
    assert(cart_rd_done(&r));

    static const struct { uint8_t at, value; } bad[] = {
        {0, 0}, {0, 6},           /* unknown operation */
        {1, 1}, {10, 1},          /* reserved */
        {2, 12}, {2, 20}, {2, 15},/* wrong record size */
        {4, 0},                   /* node 0 */
        {8, 0}, {8, 17},          /* unknown kind */
        {12, 1},                  /* Screen with a parent, and its own */
        {28, 0}, {28, 2},         /* no parent, own parent */
        {40, 0}, {40, 17}, {40, 4},/* unknown property, number given as text */
        {42, 4}, {42, 2},         /* NUL inside, non-zero padding */
        {44, 0xFF}, {46, 0x20},   /* not UTF-8 */
        {58, 3}, {60, 2},         /* number size, range */
        {72, 0}, {72, 2},         /* MOVE to nowhere, into itself */
        {92, 1}, {96, 4}, {98, 1} /* COMMIT with a node, bad hint, reserved */
    };
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        golden_poke(batch, sizeof(batch), bad[i].at, bad[i].value, batch_ok);
    }
}

static void test_commit_and_limits(void)
{
    static uint8_t big[CART_UI_BATCH_MAX + 4u];
    cart_wr_t w = cart_wr_init(big, sizeof(big));
    cart_ui_put_commit(&w, CART_REFRESH_AUTO);
    assert(batch_ok(big, w.len)); /* nothing but COMMIT is fine */
    cart_ui_put_commit(&w, CART_REFRESH_AUTO);
    assert(!batch_ok(big, w.len)); /* twice is not */

    w = cart_wr_init(big, sizeof(big));
    cart_ui_put_text(&w, 1u, CART_UI_PROP_TEXT, NULL, 0u); /* 12, then 509 * 8, then 12 */
    while (w.len < CART_UI_BATCH_MAX - 12u) cart_ui_put_remove(&w, 1u);
    cart_ui_put_commit(&w, CART_REFRESH_AUTO);
    assert(w.len == CART_UI_BATCH_MAX && cart_ui_batch_check(big, w.len) == CART_OK);
    assert(cart_ui_batch_check(big, CART_UI_BATCH_MAX + 4u) == CART_ERR_OVERFLOW);

    static char text[CART_UI_TEXT_MAX + 1u];
    memset(text, 'a', sizeof(text));
    w = cart_wr_init(big, sizeof(big));
    cart_ui_put_text(&w, 1u, CART_UI_PROP_TEXT, text, CART_UI_TEXT_MAX);
    cart_ui_put_text(&w, 1u, CART_UI_PROP_TEXT, NULL, 0u);
    cart_ui_put_commit(&w, CART_REFRESH_AUTO);
    assert(!w.bad && batch_ok(big, w.len));
    cart_ui_put_text(&w, 1u, CART_UI_PROP_TEXT, text, CART_UI_TEXT_MAX + 1u);
    assert(w.bad);
}

static void test_utf8(void)
{
    static const char *const good[] = {"", "a", "é", "字", "\U0001F600", "\xEF\xBF\xBF", "\xF4\x8F\xBF\xBF"};
    static const char *const bad[] = {
        "\x80", "\xC0\x80", "\xC1\xBF", "\xE0\x80\x80", "\xED\xA0\x80", "\xF0\x80\x80\x80",
        "\xF4\x90\x80\x80", "\xF5\x80\x80\x80", "\xE5\xAD", "a\xC3", "\xC3(", "\xFF"
    };
    for (size_t i = 0u; i < sizeof(good) / sizeof(good[0]); ++i) {
        assert(cart_utf8_valid((const uint8_t *)good[i], strlen(good[i])));
    }
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        assert(!cart_utf8_valid((const uint8_t *)bad[i], strlen(bad[i])));
    }
    assert(!cart_utf8_valid((const uint8_t *)"a\0b", 3u));
}

static bool metrics_ok(const uint8_t *buf, size_t len)
{
    cart_ui_metrics_t m;
    return cart_ui_metrics_decode(buf, len, &m) && m.width == 480u && m.height == 800u &&
           m.dpi == 220u && m.caps == (CART_UI_CAP_GRAY | CART_UI_CAP_TOUCH);
}

static bool size_req_ok(const uint8_t *buf, size_t len)
{
    uint32_t node = 0u;
    return cart_ui_size_req_decode(buf, len, &node) && node == 7u;
}

static bool size_resp_ok(const uint8_t *buf, size_t len)
{
    uint16_t width = 0u, height = 0u;
    return cart_ui_size_decode(buf, len, &width, &height) && width == 480u && height == 752u;
}

static void test_metrics(void)
{
    static const uint8_t golden[] = {0xE0, 1, 0x20, 3, 220, 0, 0, 0, 5, 0, 0, 0};
    uint8_t buf[CART_UI_METRICS_SIZE];
    cart_wr_t w = cart_wr_init(buf, sizeof(buf));
    cart_ui_metrics_encode(&w, &(cart_ui_metrics_t){480u, 800u, 220u, 5u});
    GOLDEN_ENCODED(w, golden);
    golden_cuts(golden, sizeof(golden), metrics_ok);
    golden_poke(golden, sizeof(golden), 6u, 1u, metrics_ok);

    static const uint8_t sreq_golden[] = {7, 0, 0, 0};
    w = cart_wr_init(buf, CART_UI_SIZE_REQ_SIZE);
    cart_ui_size_req_encode(&w, 7u);
    GOLDEN_ENCODED(w, sreq_golden);
    golden_cuts(sreq_golden, sizeof(sreq_golden), size_req_ok);
    golden_poke(sreq_golden, sizeof(sreq_golden), 0u, 0u, size_req_ok);
    w = cart_wr_init(buf, CART_UI_SIZE_REQ_SIZE);
    cart_ui_size_req_encode(&w, 0u);
    assert(w.bad);
    assert(!cart_ui_size_req_decode(sreq_golden, sizeof(sreq_golden), NULL));

    static const uint8_t sresp_golden[] = {0xE0, 1, 0xF0, 2};
    w = cart_wr_init(buf, CART_UI_SIZE_RESP_SIZE);
    cart_ui_size_encode(&w, 480u, 752u);
    GOLDEN_ENCODED(w, sresp_golden);
    golden_cuts(sresp_golden, sizeof(sresp_golden), size_resp_ok);
    golden_poke(sresp_golden, sizeof(sresp_golden), 0u, 0u, size_resp_ok);
    w = cart_wr_init(buf, CART_UI_SIZE_RESP_SIZE);
    cart_ui_size_encode(&w, 0u, 10u);
    assert(w.bad);
    w = cart_wr_init(buf, CART_UI_SIZE_RESP_SIZE);
    cart_ui_size_encode(&w, 10u, 0u);
    assert(w.bad);
    assert(!cart_ui_size_decode(sresp_golden, sizeof(sresp_golden), NULL, NULL));

    assert(cart_ui_node_value_ok(CART_UI_SWITCH_ROW, CART_UI_COLUMN, CART_UI_PROP_VALUE, 1u));
    assert(!cart_ui_node_value_ok(CART_UI_SWITCH_ROW, CART_UI_COLUMN, CART_UI_PROP_VALUE, 2u));
    assert(cart_ui_node_value_ok(CART_UI_PILL_GROUP, CART_UI_COLUMN, CART_UI_PROP_VALUE, 2u));
    assert(!cart_ui_node_value_ok(CART_UI_ROW_BTN, CART_UI_COLUMN, CART_UI_PROP_ITEM_INDEX, 0u));
    assert(cart_ui_node_value_ok(CART_UI_ROW_BTN, CART_UI_LIST_VIEW, CART_UI_PROP_ITEM_INDEX, 0u));

    assert(cart_ui_is_container(CART_UI_KEY_BAR) && !cart_ui_is_container(CART_UI_STEP_ROW) &&
           !cart_ui_is_container(CART_UI_VISUAL));
    assert(cart_ui_node_value_ok(CART_UI_ROW_BTN, CART_UI_KEY_BAR, CART_UI_PROP_KEY, CART_KEY_RIGHT));
    assert(!cart_ui_node_value_ok(CART_UI_ROW_BTN, CART_UI_ROW, CART_UI_PROP_KEY, CART_KEY_RIGHT));
    assert(!cart_ui_value_ok(CART_UI_PROP_KEY, CART_KEY_RIGHT + 1u));
    assert(cart_ui_node_value_ok(CART_UI_LIST_VIEW, CART_UI_COLUMN, CART_UI_PROP_STYLE, 1u));
    assert(!cart_ui_node_value_ok(CART_UI_LIST_VIEW, CART_UI_COLUMN, CART_UI_PROP_STYLE, 2u));
    assert(cart_ui_prop_is_text(CART_UI_PROP_ICON) && cart_ui_prop_allowed(CART_UI_ROW_BTN, CART_UI_PROP_ICON) &&
           !cart_ui_prop_allowed(CART_UI_TEXT, CART_UI_PROP_ICON));
    assert(cart_ui_node_value_ok(CART_UI_VISUAL, CART_UI_COLUMN, CART_UI_PROP_VALUE, 1u));
    assert(!cart_ui_node_value_ok(CART_UI_VISUAL, CART_UI_COLUMN, CART_UI_PROP_VALUE, 2u));
    assert(cart_ui_node_value_ok(CART_UI_PROGRESS, CART_UI_COLUMN, CART_UI_PROP_VALUE, 100u));
    assert(!cart_ui_node_value_ok(CART_UI_PROGRESS, CART_UI_COLUMN, CART_UI_PROP_VALUE, 101u));
    assert(cart_ui_prop_allowed(CART_UI_STEP_ROW, CART_UI_PROP_TEXT) &&
           cart_ui_prop_allowed(CART_UI_STEP_ROW, CART_UI_PROP_DETAIL) &&
           !cart_ui_prop_allowed(CART_UI_STEP_ROW, CART_UI_PROP_VALUE) &&
           !cart_ui_prop_allowed(CART_UI_VISUAL, CART_UI_PROP_TEXT));

    assert(cart_ui_node_value_ok(CART_UI_SCREEN, 0u, CART_UI_PROP_FULL_SCREEN, CART_UI_FULL_LATER) &&
           !cart_ui_node_value_ok(CART_UI_SCREEN, 0u, CART_UI_PROP_FULL_SCREEN, 3u) &&
           !cart_ui_prop_allowed(CART_UI_COLUMN, CART_UI_PROP_FULL_SCREEN));
    assert(cart_ui_node_value_ok(CART_UI_CANVAS, CART_UI_SCREEN, CART_UI_PROP_TOUCH, 2u) &&
           !cart_ui_node_value_ok(CART_UI_CANVAS, CART_UI_SCREEN, CART_UI_PROP_TOUCH, 3u) &&
           !cart_ui_prop_allowed(CART_UI_IMAGE, CART_UI_PROP_TOUCH) &&
           cart_ui_node_value_ok(CART_UI_BOTTOM_SHEET, CART_UI_SCREEN, CART_UI_PROP_STYLE, 2u) &&
           !cart_ui_prop_allowed(CART_UI_MODAL_CARD, CART_UI_PROP_STYLE) &&
           cart_ui_prop_allowed(CART_UI_TEXT_INPUT, CART_UI_PROP_TEXT) &&
           cart_ui_node_value_ok(CART_UI_TEXT_INPUT, CART_UI_COLUMN, CART_UI_PROP_STYLE, 1u) &&
           !cart_ui_node_value_ok(CART_UI_TEXT_INPUT, CART_UI_COLUMN, CART_UI_PROP_STYLE, 2u) &&
           !cart_ui_is_container(CART_UI_TEXT_INPUT));
    assert(!cart_ui_prop_is_text(CART_UI_PROP_PAGE_KEYS) &&
           cart_ui_node_value_ok(CART_UI_SCREEN, 0u, CART_UI_PROP_PAGE_KEYS, 0u) &&
           cart_ui_node_value_ok(CART_UI_SCREEN, 0u, CART_UI_PROP_PAGE_KEYS, 1u) &&
           !cart_ui_node_value_ok(CART_UI_SCREEN, 0u, CART_UI_PROP_PAGE_KEYS, 2u) &&
           !cart_ui_prop_allowed(CART_UI_COLUMN, CART_UI_PROP_PAGE_KEYS) &&
           !cart_ui_prop_allowed(CART_UI_CANVAS, CART_UI_PROP_PAGE_KEYS));
    assert(cart_ui_prop_is_text(CART_UI_PROP_SCENE) && cart_ui_prop_allowed(CART_UI_SCREEN, CART_UI_PROP_SCENE) &&
           !cart_ui_prop_allowed(CART_UI_CANVAS, CART_UI_PROP_SCENE));
    uint8_t pbuf[64];
    w = cart_wr_init(pbuf, sizeof(pbuf));
    cart_ui_put_create(&w, 1u, CART_UI_SCREEN, 0u);
    cart_ui_put_value(&w, 1u, CART_UI_PROP_PAGE_KEYS, 1u);
    cart_ui_put_commit(&w, CART_REFRESH_AUTO);
    assert(!w.bad && batch_ok(pbuf, w.len));
    cart_rd_t pr = cart_rd_init(pbuf, w.len);
    cart_ui_cmd_t pc;
    assert(cart_ui_cmd_next(&pr, &pc) && cart_ui_cmd_next(&pr, &pc) &&
           pc.prop == CART_UI_PROP_PAGE_KEYS && pc.value == 1u);
    static const uint8_t yes[] = {1, 0, 0, 0, 0}, two[] = {2, 0, 0, 0};
    bool on = false;
    assert(cart_ui_full_decode(yes, 4u, &on) && on);
    assert(!cart_ui_full_decode(yes, 3u, &on) && !cart_ui_full_decode(yes, 5u, &on) &&
           !cart_ui_full_decode(two, 4u, &on));
}

static bool range_ok(const uint8_t *buf, size_t len)
{
    cart_event_t ev = {.type = CART_EV_UI, .source_svc_id = 3u, .arg0 = 9u};
    if (len > sizeof(ev.payload)) return false;
    if (len) memcpy(ev.payload, buf, len);
    ev.payload_len = (uint16_t)len;
    cart_ui_event_t out;
    return cart_ui_event_decode(&ev, 3u, &out) && out.kind == CART_UI_EV_LIST_REQUEST_RANGE &&
           out.node_id == 9u && out.start == 20u && out.count == 10u;
}

static void test_events(void)
{
    static const uint8_t golden[] = {7, 0, 0, 0, 20, 0, 0, 0, 10, 0, 0, 0};
    const cart_ui_event_t range = {
        .kind = CART_UI_EV_LIST_REQUEST_RANGE, .node_id = 9u, .start = 20u, .count = 10u
    };
    cart_event_t ev = cart_ui_event_encode(&range, 3u, 4u);
    assert(ev.type == CART_EV_UI && ev.source_svc_id == 3u && ev.target_app_gen == 4u);
    assert(ev.coalesce_key == 9u && ev.payload_len == sizeof(golden));
    assert(memcmp(ev.payload, golden, sizeof(golden)) == 0);
    golden_cuts(golden, sizeof(golden), range_ok);
    golden_poke(golden, sizeof(golden), 0u, 8u, range_ok);
    golden_poke(golden, sizeof(golden), 2u, 1u, range_ok);
    golden_poke(golden, sizeof(golden), 8u, 0u, range_ok);

    cart_ui_event_t out;
    assert(!cart_ui_event_decode(&ev, 2u, &out)); /* another service */
    const cart_ui_event_t pill = {.kind = CART_UI_EV_PILL_SELECTED, .node_id = 5u, .value = 256};
    ev = cart_ui_event_encode(&pill, 3u, 4u);
    assert(!cart_ui_event_decode(&ev, 3u, &out));
    const cart_ui_event_t pill_ok = {.kind = CART_UI_EV_PILL_SELECTED, .node_id = 5u, .value = 255};
    ev = cart_ui_event_encode(&pill_ok, 3u, 4u);
    assert(cart_ui_event_decode(&ev, 3u, &out) && out.value == 255);

    const cart_ui_event_t up = {.kind = CART_UI_EV_STEP, .node_id = 5u, .value = 1};
    ev = cart_ui_event_encode(&up, 3u, 4u);
    assert(cart_ui_event_decode(&ev, 3u, &out) && out.kind == CART_UI_EV_STEP && out.value == 1);
    const cart_ui_event_t room = {.kind = CART_UI_EV_RESIZED, .node_id = 1u};
    ev = cart_ui_event_encode(&room, 3u, 4u);
    assert(ev.coalesce_key == 1u && cart_ui_event_decode(&ev, 3u, &out) && out.kind == CART_UI_EV_RESIZED);
    cart_ui_event_t touch = {
        .kind = CART_UI_EV_TOUCH, .node_id = 5u, .value = CART_UI_TOUCH_MOVE, .x = -2, .y = 300
    };
    ev = cart_ui_event_encode(&touch, 3u, 4u);
    assert(ev.coalesce_key == 5u && ev.payload_len == 8u && cart_ui_event_decode(&ev, 3u, &out) &&
           out.value == CART_UI_TOUCH_MOVE && out.x == -2 && out.y == 300);
    ev.payload_len = 6u;
    assert(!cart_ui_event_decode(&ev, 3u, &out));
    touch.value = CART_UI_TOUCH_UP;
    ev = cart_ui_event_encode(&touch, 3u, 4u);
    assert(ev.coalesce_key == 0u && cart_ui_event_decode(&ev, 3u, &out));
    touch.value = 6;
    ev = cart_ui_event_encode(&touch, 3u, 4u);
    assert(!cart_ui_event_decode(&ev, 3u, &out));
    const cart_ui_event_t nowhere = {.kind = CART_UI_EV_STEP, .node_id = 5u, .value = 0};
    ev = cart_ui_event_encode(&nowhere, 3u, 4u);
    assert(!cart_ui_event_decode(&ev, 3u, &out));
    const cart_ui_event_t swipe = {.kind = CART_UI_EV_SWIPE_PAGE, .node_id = 5u, .value = -1};
    ev = cart_ui_event_encode(&swipe, 3u, 4u);
    assert(ev.coalesce_key == 0u && ev.payload_len == 4u && ev.arg1 == -1);
    assert(cart_ui_event_decode(&ev, 3u, &out) && out.kind == CART_UI_EV_SWIPE_PAGE && out.value == -1);
    ev.arg1 = 0;
    assert(!cart_ui_event_decode(&ev, 3u, &out));
    ev.arg1 = 1;
    ev.type = CART_EV_KEY;
    assert(!cart_ui_event_decode(&ev, 3u, &out));
}

static bool surface_ok(const uint8_t *buf, size_t len)
{
    cart_ui_surface_head_t h;
    return cart_ui_surface_decode(buf, len, &h) == CART_OK;
}

static void test_surface(void)
{
    static const uint8_t sample[] = {3, 0, 2, 0, 2, 0, 2, 1, 0xab, 0xc0, 0xde, 0xf0};
    cart_ui_surface_head_t h = {3u, 2u, 2u, CART_PIX_I4, CART_REFRESH_FAST};
    uint8_t buf[8];
    cart_wr_t w = cart_wr_init(buf, sizeof(buf));
    cart_ui_surface_head_encode(&w, &h);
    assert(!w.bad && w.len == sizeof(buf) && memcmp(buf, sample, w.len) == 0);
    golden_cuts(sample, sizeof(sample), surface_ok);
    golden_poke(sample, sizeof(sample), 0u, 0u, surface_ok);
    golden_poke(sample, sizeof(sample), 0u, 5u, surface_ok);
    golden_poke(sample, sizeof(sample), 6u, 6u, surface_ok);
    golden_poke(sample, sizeof(sample), 7u, 4u, surface_ok);
    static const uint8_t large[] = {1, 0, 0xff, 0xff, 0xff, 0xff, 3, 0};
    assert(cart_ui_surface_decode(large, 8u + 65535u * 65535u, &h) == CART_ERR_QUOTA);
}

int main(void)
{
    test_surface();
    test_batch();
    test_commit_and_limits();
    test_utf8();
    test_metrics();
    test_events();
    return 0;
}
