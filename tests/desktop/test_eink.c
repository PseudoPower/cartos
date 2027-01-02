/* The port to electronic paper on a display that is none. */
#include "cart_eink.h"
#include "paper_keys.h"
#include "cart_ui_v1.h"

#include <stdlib.h>
#include <string.h>

#undef NDEBUG
#include <assert.h>

#define W 20u
#define H 16u

static struct {
    bool lends;
    bsp_pixel_format_t fmt;
    uint8_t lent[W * H], seen[W * H]; /* seen: 0..15 */
    uint32_t submits, fails;
    bsp_refresh_mode_t mode;
    bool whole;
    bsp_rect_t dirty;
    int held, wakes, done;
} x;

static void caps_of(void *ctx, bsp_display_caps_t *c) { (void)ctx; c->native_format = x.fmt; }

static bsp_err_t lend(void *ctx, bsp_framebuffer_t *fb)
{
    (void)ctx;
    if (!x.lends) return BSP_ERR_NOT_SUPPORTED;
    *fb = (bsp_framebuffer_t){x.lent, W, H, W / 2u, BSP_PIXFMT_I4};
    return BSP_OK;
}

static bsp_err_t submit(void *ctx, const bsp_frame_view_t *f, const bsp_rect_t *dirty, bsp_refresh_mode_t mode,
                        uint32_t *seq)
{
    (void)ctx;
    assert(x.held == 1 && f->width == W && f->height == H && f->format == x.fmt);
    ++x.submits;
    x.mode = mode;
    x.whole = !dirty;
    if (dirty) x.dirty = *dirty;
    if (x.fails != 0u) { --x.fails; return BSP_ERR_IO; }
    for (uint32_t j = 0u; j < H; ++j) {
        for (uint32_t i = 0u; i < W; ++i) {
            const uint8_t *row = f->pixels + j * f->stride_bytes;
            x.seen[j * W + i] = (uint8_t)(f->format == BSP_PIXFMT_I4 ? (row[i / 2u] >> (i % 2u ? 0u : 4u)) & 15u
                                          : (row[i / 8u] >> (7u - i % 8u)) & 1u ? 15u : 0u);
        }
    }
    *seq = x.submits;
    return BSP_OK;
}

static bool enter(void *ctx) { (void)ctx; ++x.held; return true; }
static void leave(void *ctx) { (void)ctx; --x.held; }
static void count(void *ctx) { ++*(int *)ctx; }
static void *get(void *ctx, size_t n) { (void)ctx; return malloc(n); }
static void nothing(void *ctx) { (void)ctx; }

static const bsp_display_ops_t ops = {.get_caps = caps_of, .get_framebuffer = lend, .submit = submit};
static const bsp_display_t display = {.ops = &ops};
static const bsp_board_profile_t board = {
    .contract_major = EINK_BSP_CONTRACT_MAJOR,
    .panel = {.width = W, .height = H, .insets = {.left = 2u, .right = 1u, .top = 3u, .bottom = 1u}, .dpi = 200u}
};

static uint8_t at(uint32_t px, uint32_t py) { return x.seen[py * W + px]; }

static void dot(const cart_panel_t *p, uint16_t px, uint16_t py, uint8_t grey, cart_refresh_hint_t hint)
{
    p->flush(p->ctx, px, py, 1u, 1u, &grey, 1u, true, hint);
}

/* Each time another picture. */
static void change(const cart_panel_t *p, cart_refresh_hint_t hint)
{
    dot(p, 1u, 1u, at(3u, 4u) == 0u ? 255u : 0u, hint);
}

static void frame(bool lends, bsp_pixel_format_t fmt)
{
    memset(&x, 0, sizeof(x));
    x.lends = lends;
    x.fmt = fmt;
    static cart_eink_t e;
    const cart_eink_cfg_t cfg = {
        .sys = {.alloc_fn = get}, .board = &board, .display = &display, .work = {count, &x.wakes},
        .done = {count, &x.done}, .guard = {enter, leave, NULL}, .clear_every = 4u
    };
    assert(cart_eink_init(&e, &cfg) == CART_OK && cart_eink_ready(&e));
    assert(cart_eink_work(&e) == CART_WORK_IDLE && x.submits == 0u);
    const cart_panel_t p = cart_eink_panel(&e, 0u);
    assert(p.width == 17u && p.height == 12u && p.dpi == 200u);

    /* Two parts of one picture, moved by the bezel. Never partial the first time. */
    const uint8_t rows[6] = {0u, 255u, 0u, 255u, 0u, 255u};
    p.flush(p.ctx, 0u, 0u, 2u, 2u, rows, 3u, false, CART_REFRESH_FAST);
    assert(cart_eink_ready(&e));
    dot(&p, 16u, 11u, 100u, CART_REFRESH_FAST);
    assert(!cart_eink_ready(&e) && x.wakes == 1 && cart_eink_show(&e, NULL, 0u, 0u) == CART_ERR_BUSY);
    assert(cart_eink_work(&e) == CART_WORK_IDLE && cart_eink_ready(&e) && x.done == 1 && x.held == 0);
    assert(x.mode == BSP_REFRESH_FULL && x.whole);
    assert(at(2u, 3u) == 0u && at(3u, 3u) == 15u && at(2u, 4u) == 15u && at(3u, 4u) == 0u && at(0u, 0u) == 15u);
    assert(at(18u, 14u) == (fmt == BSP_PIXFMT_I4 ? 6u : 0u));

    /* What changed, then every fourth a clear one. */
    dot(&p, 1u, 1u, 255u, CART_REFRESH_FAST);
    (void)cart_eink_work(&e);
    assert(x.mode == BSP_REFRESH_FAST && !x.whole && x.dirty.x == 3 && x.dirty.y == 4 && x.dirty.width == 1);
    dot(&p, 1u, 1u, 0u, CART_REFRESH_AUTO);
    (void)cart_eink_work(&e);
    assert(x.mode == BSP_REFRESH_BALANCED);
    const uint32_t submits = x.submits;
    dot(&p, 1u, 1u, 0u, CART_REFRESH_AUTO); /* as it is there already */
    assert(cart_eink_ready(&e) && cart_eink_work(&e) == CART_WORK_IDLE && x.submits == submits);
    change(&p, CART_REFRESH_AUTO);
    (void)cart_eink_work(&e);
    change(&p, CART_REFRESH_FAST); /* nobody is there: it does not blink */
    (void)cart_eink_work(&e);
    assert(x.mode == BSP_REFRESH_FAST);
    cart_eink_used(&e);
    change(&p, CART_REFRESH_FAST);
    (void)cart_eink_work(&e);
    assert(x.mode == BSP_REFRESH_CLEAR && x.whole);
    cart_eink_policy(&e, 2u); /* as the application wants it */
    for (uint32_t i = 0u; i < 4u; ++i) {
        change(&p, CART_REFRESH_FAST);
        (void)cart_eink_work(&e);
        assert(x.mode == (i % 2u != 0u ? BSP_REFRESH_CLEAR : BSP_REFRESH_FAST));
    }
    cart_eink_policy(&e, CART_UI_CLEAR_ASKED);
    for (uint32_t i = 1u; i <= CART_EINK_MOST; ++i) {
        cart_eink_used(&e);
        change(&p, CART_REFRESH_FAST);
        (void)cart_eink_work(&e);
        assert((x.mode == BSP_REFRESH_CLEAR) == (i == CART_EINK_MOST));
    }
    cart_eink_policy(&e, CART_UI_CLEAR_AUTO);
    change(&p, CART_REFRESH_QUALITY);
    (void)cart_eink_work(&e);
    assert(x.mode == BSP_REFRESH_CLEAR);

    /* A failure is tried again, and the next picture makes up for it. */
    x.fails = 1u;
    change(&p, CART_REFRESH_FAST);
    assert(cart_eink_work(&e) != CART_WORK_IDLE && !cart_eink_ready(&e));
    assert(cart_eink_work(&e) == CART_WORK_IDLE && cart_eink_ready(&e) && x.mode == BSP_REFRESH_FULL);
    assert(atomic_load(&e.failed) == 0u);
    x.fails = 3u;
    change(&p, CART_REFRESH_FAST);
    for (uint32_t i = 0u; i < 3u; ++i) (void)cart_eink_work(&e);
    assert(cart_eink_ready(&e) && atomic_load(&e.failed) == 1u && atomic_load(&e.shown) == 12u + CART_EINK_MOST);
    change(&p, CART_REFRESH_FAST);
    (void)cart_eink_work(&e);
    assert(x.mode == BSP_REFRESH_FULL && atomic_load(&e.shown) == 13u + CART_EINK_MOST);

    /* The host's own picture, in the middle of the whole panel. */
    static const uint8_t picture[4] = {0x7Fu, 0xC0u, 0xFFu, 0x80u}; /* 10 by 2 */
    assert(cart_eink_show(&e, picture, W + 1u, 2u) == CART_ERR_INVALID);
    assert(cart_eink_show(&e, picture, 10u, 2u) == CART_OK);
    (void)cart_eink_work(&e);
    uint32_t black = 0u;
    for (uint32_t i = 0u; i < W * H; ++i) black += x.seen[i] == 0u;
    assert(black == 2u && at(5u, 7u) == 0u && at(14u, 8u) == 0u);
    if (!x.lends) free(e.frame.pixels);
}

static cart_eink_input_t in;

static void touch(bool pressed, int16_t px, int16_t py)
{
    cart_eink_input_put(&(bsp_input_event_t){
        .type = BSP_INPUT_EVENT_TOUCH, .u.touch = {.pressed = pressed, .x = px, .y = py}}, &in);
}

static void input(void)
{
    const cart_sys_hal_t sys = {.lock_fn = nothing, .unlock_fn = nothing};
    cart_eink_input_init(&in, &sys, &board);
    cart_eink_event_t e;
    assert(!cart_eink_input_take(&in, &e));
    touch(true, 5, 5);
    for (int16_t i = 6; i < 60; ++i) touch(true, i, 6);
    touch(false, 0, 0);
    cart_eink_input_put(&(bsp_input_event_t){
        .type = BSP_INPUT_EVENT_KEY, .timestamp_us = 7, .u.key = {.key = BSP_KEY_PAGE_NEXT, .pressed = true}}, &in);
    assert(cart_eink_input_take(&in, &e) && e.touch && e.pressed && e.x == 3 && e.y == 2);
    assert(cart_eink_input_take(&in, &e) && e.touch && e.pressed && e.x == 16 && e.y == 3);
    assert(cart_eink_input_take(&in, &e) && e.touch && !e.pressed && e.x == 0 && e.y == 0);
    assert(cart_eink_input_take(&in, &e) && !e.touch && e.pressed && e.key == BSP_KEY_PAGE_NEXT && e.at_us == 7u);
    assert(!cart_eink_input_take(&in, &e));
    /* The table of keys goes by the numbers of the boards. */
    assert((int)PAPER_KEY_POWER == BSP_KEY_POWER && (int)PAPER_KEY_BOOT == BSP_KEY_BOOT &&
           (int)PAPER_KEY_VOLUME_UP == BSP_KEY_VOL_UP && (int)PAPER_KEY_VOLUME_DOWN == BSP_KEY_VOL_DOWN &&
           (int)PAPER_KEY_PAGE_PREV == BSP_KEY_PAGE_PREV && (int)PAPER_KEY_PAGE_NEXT == BSP_KEY_PAGE_NEXT &&
           (int)PAPER_KEY_BACK == BSP_KEY_BACK && (int)PAPER_KEY_CONFIRM == BSP_KEY_CONFIRM &&
           (int)PAPER_KEY_HOME == BSP_KEY_HOME && (int)PAPER_KEY_COVER_HOME == BSP_KEY_COVER_HOME &&
           (int)PAPER_KEY_COVER_PREV == BSP_KEY_COVER_PREV && (int)PAPER_KEY_COVER_NEXT == BSP_KEY_COVER_NEXT);

    /* Nobody takes anything for long: the end is right. */
    for (uint32_t i = 0u; i < 50u; ++i) {
        touch(true, 5, 5);
        touch(false, 5, 5);
    }
    uint32_t n = 0u;
    while (cart_eink_input_take(&in, &e)) ++n;
    assert(n == CART_EINK_EVENTS && !e.pressed);
}

int main(void)
{
    frame(true, BSP_PIXFMT_I4);
    frame(false, BSP_PIXFMT_I4);
    frame(false, BSP_PIXFMT_I1);
    input();
    return 0;
}
