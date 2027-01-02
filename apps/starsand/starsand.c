#include "sand.h"
#include "cart_text.h"
#include "cart_timer_v1.h"
#include "cart_ui.h"

#include <string.h>

enum { ACROSS = COLS + 4, BUTTONS = 5, FRAME_BYTES = 65536, GHOST = 5 };

typedef struct {
    sand_t game;
    cart_ui_t ui;
    uint32_t image, status, menu, button[BUTTONS];
    uint16_t timer;
    bool compact;
    int cell, stride, pack;
    uint8_t batch[1024];
    uint8_t tile[GHOST + 1][512];
    uint8_t frame[CART_UI_SURFACE_HEAD_SIZE + FRAME_BYTES];
} state_t;

/* Original 8x8 seals, shared by the monochrome and grayscale renderers.
 * Cache each at the final scale. Subsequent frames copy whole packed rows. */
static void make_tiles(state_t *s)
{
    static const uint8_t shape[][8] = {
        {0,0,0,0,0,0,0,0},
        {0x00,0x18,0x3c,0x7e,0x7e,0x3c,0x18,0x00},
        {0x00,0x3c,0x66,0x42,0x42,0x66,0x3c,0x00},
        {0x00,0x18,0x18,0x7e,0x7e,0x18,0x18,0x00},
        {0x00,0x66,0x66,0x00,0x00,0x66,0x66,0x00},
        {0x00,0x66,0x42,0x00,0x00,0x42,0x66,0x00}
    };
    static const uint8_t ink[] = {11, 0, 2, 4, 6, 10};
    const int c = s->cell;
    memset(s->tile, 255, sizeof(s->tile));
    for (int t = 0; t <= GHOST; ++t) {
        for (int y = 0; y < c; ++y) {
            const uint8_t row = shape[t][(8 * y + 4) / c];
            for (int x = 0; x < c; ++x) {
                const bool on = t ? (row & (128u >> ((8 * x + 4) / c))) != 0u : x == c / 2 && y == c / 2;
                if (!on) continue;
                uint8_t *p = &s->tile[t][(y * c + x) / s->pack];
                if (s->pack == 8) *p &= (uint8_t)~(128u >> (x % 8));
                else *p &= (uint8_t)(x % 2 ? 240 + ink[t] : 15 + 16 * ink[t]);
            }
        }
    }
}

static uint8_t *pixel_row(state_t *s, int x, int y)
{
    return s->frame + CART_UI_SURFACE_HEAD_SIZE + y * s->stride + x / s->pack;
}

static void stamp(state_t *s, int x, int y, int t)
{
    const int bytes = s->cell / s->pack;
    for (int i = 0; i < s->cell; ++i) {
        memcpy(pixel_row(s, x, y + i), s->tile[t] + i * bytes, (size_t)bytes);
    }
}

static void draw_cluster(state_t *s, cluster_t c, bool ghost)
{
    for (int i = 0; i < STONES; ++i) {
        int x, y;
        sand_point(&c, i, &x, &y);
        stamp(s, s->pack + x * s->cell, 2 + y * s->cell, ghost ? GHOST : c.sign[i]);
    }
}

static void draw(state_t *s)
{
    const int c = s->cell, h = ROWS * c + 4, b = s->pack;
    const sand_t *g = &s->game;
    memset(s->frame + CART_UI_SURFACE_HEAD_SIZE, 255, (size_t)(h * s->stride));
    /* Side rails, landing line, then the well. */
    for (int y = 0; y < h; ++y) {
        *pixel_row(s, 0, y) = b == 8 ? 0xfcu : 0u;
        *pixel_row(s, b + COLS * c, y) = b == 8 ? 0x3fu : 0u;
    }
    for (int y = h - 2; y < h; ++y) memset(pixel_row(s, b, y), 0, (size_t)(COLS * c / b));
    for (int y = 0; y < ROWS; ++y) {
        for (int x = 0; x < COLS; ++x) stamp(s, b + x * c, 2 + y * c, g->well[y][x]);
    }
    if (!g->over) {
        cluster_t shadow = g->active;
        shadow.y += sand_distance(g);
        draw_cluster(s, shadow, true);
        draw_cluster(s, g->active, false);
    }
    /* A down arrow, the next cluster and ten marks to the next level. */
    const int left = 2 * b + (COLS + 1) * c;
    const int half = c / b;
    for (int y = 0; y < c; ++y) {
        const int inset = y / b;
        memset(pixel_row(s, left + inset * b, 2 + y), 0, (size_t)(2 * (half - inset)));
    }
    cluster_t next = g->next;
    next.x = COLS + 2;
    next.y = 2;
    draw_cluster(s, next, false);
    for (int i = 0; i < 10; ++i) {
        const int y = (ROWS - 1) * c - i * c * 3 / 4;
        const bool filled = (uint32_t)i < g->cleared % 20u / 2u;
        for (int j = 0; j < (filled ? c / 3 : 1); ++j) {
            memset(pixel_row(s, left, y + j), filled ? 0 : 0x99, (size_t)(2 * half));
        }
    }
}

static void status(state_t *s)
{
    const sand_t *g = &s->game;
    char line[104];
    cart_text_t t = cart_text(line, sizeof(line));
    cart_text_add(&t, g->over ? "游戏结束" : g->paused ? "已暂停" : "分数");
    cart_text_add(&t, "  ");
    cart_text_u32(&t, g->score);
    if (!s->compact) {
        cart_text_add(&t, "     等级  ");
        cart_text_u32(&t, 1u + g->cleared / 20u);
        cart_text_add(&t, "     连锁  ");
        cart_text_u32(&t, g->chain);
    }
    cart_ui_text(&s->ui, s->status, CART_UI_PROP_TEXT, line);
    if (s->menu) cart_ui_text(&s->ui, s->menu, CART_UI_PROP_TEXT, g->over ? "重开" : g->paused ? "继续" : "暂停");
}

static bool render(state_t *s)
{
    draw(s);
    const uint16_t width = (uint16_t)(s->stride * s->pack);
    const uint16_t height = (uint16_t)(ROWS * s->cell + 4);
    cart_handle_t handle;
    cart_ui_t *ui = &s->ui;
    if (cart_ui_surface(ui, s->frame, sizeof(s->frame), width, height, (uint16_t)s->stride,
                        s->pack == 8 ? CART_PIX_I1 : CART_PIX_I4, CART_REFRESH_FAST, &handle) != CART_OK) {
        return false;
    }
    status(s);
    cart_ui_set(ui, s->image, CART_UI_PROP_SURFACE, handle);
    const cart_err_t err = cart_ui_commit(ui, CART_REFRESH_FAST);
    return cart_handle_drop(handle) == CART_OK && err == CART_OK;
}

static uint32_t label(cart_ui_t *ui, uint32_t parent, cart_ui_kind_t kind, const char *text)
{
    const uint32_t id = cart_ui_add(ui, kind, parent);
    cart_ui_text(ui, id, CART_UI_PROP_TEXT, text);
    if (kind == CART_UI_TEXT) cart_ui_set(ui, id, CART_UI_PROP_ALIGN, 1u);
    return id;
}

static bool layout(state_t *s)
{
    cart_ui_t *ui = &s->ui;
    cart_ui_metrics_t m;
    if (cart_ui_metrics(ui, &m) != CART_OK) return false;
    const uint32_t root = cart_ui_add(ui, CART_UI_SCREEN, 0u);
    if ((m.caps & (uint32_t)CART_UI_CAP_STATUS_BAR) != 0u) {
        cart_ui_set(ui, root, CART_UI_PROP_FULL_SCREEN, CART_UI_FULL_FIRST);
    }
    s->compact = m.height < 360u || m.width < 360u;
    if (!s->compact && m.height >= 560u) {
        const uint32_t top = label(ui, root, CART_UI_TOP_BAR, "星砂");
        s->menu = label(ui, top, CART_UI_ROW_BTN, "暂停");
    }
    s->status = cart_ui_add(ui, CART_UI_TEXT, root);
    cart_ui_set(ui, s->status, CART_UI_PROP_ALIGN, 1u);
    cart_ui_set(ui, s->status, CART_UI_PROP_STYLE, 2u);
    status(s);
    const uint32_t area = cart_ui_add(ui, CART_UI_ROW, root);
    cart_ui_set(ui, area, CART_UI_PROP_WEIGHT, 1u);
    cart_ui_set(ui, area, CART_UI_PROP_ALIGN, 1u);
    s->image = cart_ui_add(ui, CART_UI_IMAGE, area);
    if (!s->compact) {
        if (m.height >= 560u) {
            const uint32_t tip = label(ui, root, CART_UI_TEXT, "同纹四连消除 · 点棋盘旋转");
            cart_ui_set(ui, tip, CART_UI_PROP_STYLE, 2u);
        }
        const uint32_t row = cart_ui_add(ui, CART_UI_ROW, root);
        if (!s->menu) s->menu = label(ui, row, CART_UI_ROW_BTN, "暂停");
        static const char names[][8] = {"左移", "旋转", "右移", "下落", "落底"};
        static const char short_names[][4] = {"左", "转", "右", "下", "落"};
        for (int i = 0; i < BUTTONS; ++i) {
            const char *name = m.width >= (m.height >= 560u ? 480u : 600u) ? names[i] : short_names[i];
            s->button[i] = label(ui, row, CART_UI_ROW_BTN, name);
        }
    }
    uint16_t w, h;
    if (cart_ui_commit(ui, CART_REFRESH_AUTO) != CART_OK || cart_ui_size(ui, area, &w, &h) != CART_OK) {
        return false;
    }
    /* Pack a larger board in one bit on tall screens. A cell is always
     * byte-aligned, so replacing it touches no adjacent pixels. */
    s->pack = w >= 400u && h >= 452u && (!(m.caps & CART_UI_CAP_GRAY) || h >= 660u) ? 8 : 2;
    const int max = s->pack == 8 ? 48 : 26;
    for (int c = max; c >= 4; c -= s->pack) {
        if (ACROSS * c + 2 * s->pack > w || ROWS * c + 4 > h) continue;
        const int stride = ACROSS * c / s->pack + 2;
        if (stride * (ROWS * c + 4) > FRAME_BYTES || c * c / s->pack > (int)sizeof(s->tile[0])) continue;
        s->cell = c;
        s->stride = stride;
        make_tiles(s);
        return true;
    }
    return false;
}

static bool schedule(state_t *s)
{
    uint8_t buf[CART_TIMER_SET_SIZE];
    cart_wr_t w = cart_wr_init(buf, sizeof(buf));
    const bool stop = s->game.paused || s->game.over;
    if (stop) cart_timer_cancel_encode(&w, 1u);
    else cart_timer_set_encode(&w, &(cart_timer_set_t){1u, sand_period(&s->game), CART_TIMER_FLAG_REPEAT});
    return cart_svc_call(s->timer, stop ? CART_TIMER_OP_CANCEL : CART_TIMER_OP_SET,
                         buf, w.len, NULL, NULL) == CART_OK;
}

static bool start(state_t *s)
{
    uint16_t svc;
    if (cart_svc_bind(CART_UI_SERVICE, CART_UI_VERSION, &svc) != CART_OK ||
        cart_svc_bind(CART_TIMER_SERVICE, CART_TIMER_VERSION, &s->timer) != CART_OK) return false;
    cart_ui_init(&s->ui, svc, s->batch, sizeof(s->batch));
    uint8_t buf[CART_TIMER_NOW_SIZE];
    size_t len = sizeof(buf);
    uint64_t ms;
    if (cart_svc_call(s->timer, CART_TIMER_OP_NOW_MS, NULL, 0u, buf, &len) != CART_OK ||
        !cart_timer_now_decode(buf, len, &ms)) return false;
    sand_start(&s->game, (uint32_t)ms);
    return layout(s) && render(s) && schedule(s);
}

static uint32_t tapped(const state_t *s, uint32_t id)
{
    static const uint32_t keys[] = {CART_KEY_LEFT, CART_KEY_UP, CART_KEY_RIGHT, CART_KEY_DOWN, CART_KEY_SELECT};
    if (id == s->image) return s->game.over || s->game.paused ? CART_KEY_MENU : CART_KEY_UP;
    if (id == s->menu) return CART_KEY_MENU;
    for (int i = 0; i < BUTTONS; ++i) if (id == s->button[i]) return keys[i];
    return UINT32_MAX;
}

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev) return CART_APP_WAIT;
    if (ev->type == CART_EV_APP_START) return start(s) ? CART_APP_WAIT : CART_APP_FAIL;
    uint32_t key, id, count;
    cart_ui_event_t e;
    if (ev->type == CART_EV_KEY) key = ev->arg0;
    else if (cart_timer_event_decode(ev, s->timer, &id, &count) && id == 1u) key = 0u;
    else if (cart_ui_event_decode(ev, s->ui.svc_id, &e) && e.kind == CART_UI_EV_CLICK) key = tapped(s, e.node_id);
    else return CART_APP_WAIT;
    if (key == CART_KEY_BACK) return CART_APP_EXIT;
    if (key == UINT32_MAX || (key != CART_KEY_MENU && (s->game.paused || s->game.over))) return CART_APP_WAIT;
    const uint32_t period = sand_period(&s->game);
    sand_action(&s->game, key);
    if ((key == CART_KEY_MENU || s->game.over || period != sand_period(&s->game)) && !schedule(s)) {
        return CART_APP_FAIL;
    }
    return render(s) ? CART_APP_WAIT : CART_APP_FAIL;
}

const cart_app_entry_t app_starsand = {sizeof(state_t), on_event};
