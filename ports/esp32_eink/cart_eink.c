#include "cart_eink.h"

#include "cart_ui_v1.h"

#include <string.h>

#define TRIES    3u
#define RETRY_US 100000u

/* ---- Panel ---- */

static void hand_over(cart_eink_t *e, bsp_refresh_mode_t mode)
{
    e->mode = mode;
    e->tries = 0u;
    atomic_store(&e->busy, true);
    cart_notify(&e->cfg.work);
}

void cart_eink_policy(cart_eink_t *e, uint32_t every) { e->every = (uint8_t)every; }
void cart_eink_used(cart_eink_t *e) { e->used = true; }

static bool clear_due(const cart_eink_t *e)
{
    const uint32_t n = e->since_clear + 1u;
    if (e->cfg.clear_every == 0u) return false;
    if (n >= CART_EINK_MOST) return true;
    if (e->every == CART_UI_CLEAR_AUTO) return e->used && n >= e->cfg.clear_every;
    return e->every != CART_UI_CLEAR_ASKED && n >= e->every;
}

static void flush(void *ctx, uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint8_t *grey, size_t stride,
                  bool last, cart_refresh_hint_t hint)
{
    static const bsp_refresh_mode_t mode[] = {
        [CART_REFRESH_AUTO] = BSP_REFRESH_BALANCED, [CART_REFRESH_FAST] = BSP_REFRESH_FAST,
        [CART_REFRESH_QUALITY] = BSP_REFRESH_CLEAR, [CART_REFRESH_FULL] = BSP_REFRESH_FULL
    };
    cart_eink_t *e = (cart_eink_t *)ctx;
    const bsp_insets_t *in = &e->cfg.board->panel.insets;
    e->canvas.flush(e->canvas.ctx, (uint16_t)(x + in->left), (uint16_t)(y + in->top), w, h, grey, stride, last, hint);
    if (!last) return;
    bsp_refresh_mode_t m = mode[hint];
    if (e->frame.x0 == e->frame.x1 && m < BSP_REFRESH_CLEAR && !e->unsure) return; /* all of it is there already */
    if (e->unsure) m = BSP_REFRESH_FULL;
    else if (m < BSP_REFRESH_CLEAR && clear_due(e)) m = BSP_REFRESH_CLEAR;
    e->used = false;
    e->since_clear = m < BSP_REFRESH_CLEAR ? (uint16_t)(e->since_clear + 1u) : 0u;
    hand_over(e, m);
}

static cart_pixel_fmt_t format_of(bsp_pixel_format_t fmt)
{
    return fmt == BSP_PIXFMT_I1 ? CART_PIX_I1 : fmt == BSP_PIXFMT_I4 ? CART_PIX_I4 : CART_PIX_L8;
}

cart_err_t cart_eink_init(cart_eink_t *e, const cart_eink_cfg_t *cfg)
{
    memset(e, 0, sizeof(*e));
    if (!cfg->board || cfg->board->contract_major != EINK_BSP_CONTRACT_MAJOR || !cfg->display) return CART_ERR_INVALID;
    e->cfg = *cfg;
    atomic_init(&e->busy, false);
    atomic_init(&e->shown, 0u);
    atomic_init(&e->failed, 0u);
    const bsp_panel_geometry_t *g = &cfg->board->panel;
    const bsp_display_ops_t *ops = cfg->display->ops;
    if (g->insets.left + g->insets.right >= g->width || g->insets.top + g->insets.bottom >= g->height) {
        return CART_ERR_INVALID;
    }
    bsp_framebuffer_t fb = {0};
    const bsp_err_t err = ops->get_framebuffer ? ops->get_framebuffer(cfg->display->ctx, &fb) : BSP_ERR_NOT_SUPPORTED;
    if (err == BSP_ERR_NO_MEM) return CART_ERR_NOMEM;
    if (err == BSP_OK && (fb.width != g->width || fb.height != g->height)) return CART_ERR_INVALID;
    if (err != BSP_OK) {
        bsp_display_caps_t caps = {0};
        ops->get_caps(cfg->display->ctx, &caps);
        fb.format = caps.native_format;
        fb.stride_bytes = (uint16_t)(fb.format == BSP_PIXFMT_I1 ? (g->width + 7u) / 8u
                                     : fb.format == BSP_PIXFMT_I4 ? (g->width + 1u) / 2u : g->width);
        fb.pixels = (uint8_t *)cfg->sys.alloc_fn(cfg->sys.ctx, (size_t)fb.stride_bytes * g->height);
        if (!fb.pixels) return CART_ERR_NOMEM;
    }
    memset(fb.pixels, 0xFF, (size_t)fb.stride_bytes * g->height);
    e->fmt = fb.format;
    e->unsure = true; /* whatever was there before */
    e->canvas = cart_soft_panel_interface(&e->frame, g->dpi, 0u);
    return cart_soft_panel_wrap(&e->frame, g->width, g->height, format_of(fb.format), fb.pixels, fb.stride_bytes);
}

cart_panel_t cart_eink_panel(cart_eink_t *e, uint32_t caps)
{
    const bsp_panel_geometry_t *g = &e->cfg.board->panel;
    return (cart_panel_t){
        .ctx = e, .width = (uint16_t)(g->width - g->insets.left - g->insets.right),
        .height = (uint16_t)(g->height - g->insets.top - g->insets.bottom), .dpi = g->dpi, .caps = caps, .flush = flush
    };
}

bool cart_eink_ready(const cart_eink_t *e) { return !atomic_load(&e->busy); }

uint32_t cart_eink_work(void *eink)
{
    cart_eink_t *e = (cart_eink_t *)eink;
    if (!atomic_load(&e->busy)) return CART_WORK_IDLE;
    const bsp_display_t *d = e->cfg.display;
    const cart_soft_panel_t *f = &e->frame;
    const bsp_frame_view_t view = {
        .pixels = f->pixels, .width = f->width, .height = f->height, .stride_bytes = (uint16_t)f->stride, .format = e->fmt
    };
    const bsp_rect_t dirty = {(int16_t)f->x0, (int16_t)f->y0, (int16_t)(f->x1 - f->x0), (int16_t)(f->y1 - f->y0)};
    const bool part = e->mode < BSP_REFRESH_CLEAR && dirty.width > 0;
    bsp_err_t err = BSP_ERR_BUSY;
    if (cart_guard_enter(&e->cfg.guard)) {
        uint32_t seq = 0u;
        err = d->ops->submit(d->ctx, &view, part ? &dirty : NULL, e->mode, &seq);
        if (err == BSP_OK && d->ops->wait) err = d->ops->wait(d->ctx, seq, UINT32_MAX);
        cart_guard_leave(&e->cfg.guard);
    }
    if (err != BSP_OK) {
        e->unsure = true;
        e->mode = BSP_REFRESH_FULL;
        if (++e->tries < TRIES) return RETRY_US;
        atomic_fetch_add(&e->failed, 1u);
    } else {
        e->unsure = false;
        atomic_fetch_add(&e->shown, 1u);
    }
    e->frame.x0 = e->frame.x1 = e->frame.y0 = e->frame.y1 = 0u;
    atomic_store(&e->busy, false);
    cart_notify(&e->cfg.done);
    return CART_WORK_IDLE;
}

cart_err_t cart_eink_show(cart_eink_t *e, const uint8_t *picture, uint16_t width, uint16_t height)
{
    if (!cart_eink_ready(e)) return CART_ERR_BUSY;
    cart_soft_panel_t *f = &e->frame;
    if (picture && (width > f->width || height > f->height)) return CART_ERR_INVALID;
    memset(f->pixels, 0xFF, (size_t)f->stride * f->height);
    const uint32_t x0 = ((uint32_t)f->width - width) / 2u, y0 = ((uint32_t)f->height - height) / 2u;
    for (uint32_t y = 0u; picture && y < height; ++y) {
        const uint8_t *row = picture + (size_t)y * ((width + 7u) / 8u);
        for (uint32_t x = 0u; x < width; ++x) {
            const uint8_t grey = (uint8_t)((row[x / 8u] >> (7u - x % 8u)) & 1u ? 255u : 0u);
            if (grey == 0u) e->canvas.flush(f, (uint16_t)(x0 + x), (uint16_t)(y0 + y), 1u, 1u, &grey, 1u, false, CART_REFRESH_AUTO);
        }
    }
    e->since_clear = 0u;
    hand_over(e, BSP_REFRESH_FULL);
    return CART_OK;
}

/* ---- Input ---- */

void cart_eink_input_init(cart_eink_input_t *in, const cart_sys_hal_t *sys, const bsp_board_profile_t *board)
{
    memset(in, 0, sizeof(*in));
    in->sys = *sys;
    in->geometry = board->panel;
}

static int16_t on_canvas(int32_t at, int32_t from, int32_t size)
{
    const int32_t v = at - from;
    return (int16_t)(v < 0 ? 0 : v >= size ? size - 1 : v);
}

void cart_eink_input_put(const bsp_input_event_t *event, void *input)
{
    cart_eink_input_t *in = (cart_eink_input_t *)input;
    const bsp_panel_geometry_t *g = &in->geometry;
    cart_eink_event_t e = {.touch = event->type == BSP_INPUT_EVENT_TOUCH};
    if (e.touch) {
        if (event->u.touch.contact_id != 0u) return;
        e.pressed = event->u.touch.pressed;
        e.x = on_canvas(event->u.touch.x, g->insets.left, g->width - g->insets.left - g->insets.right);
        e.y = on_canvas(event->u.touch.y, g->insets.top, g->height - g->insets.top - g->insets.bottom);
    } else {
        e.pressed = event->u.key.pressed;
        e.key = event->u.key.key;
    }
    in->sys.lock_fn(in->sys.ctx);
    const cart_eink_event_t *tail = &in->event[(in->first + in->count - 1u) % CART_EINK_EVENTS];
    const cart_eink_event_t *before = &in->event[(in->first + in->count - 2u) % CART_EINK_EVENTS];
    /* Of a movement the latest place counts, but the place where it began stays.
     * When full, the last one goes: how things stand at the end is right. */
    const bool moved = e.touch && e.pressed && in->count >= 2u && tail->touch && tail->pressed &&
                       before->touch && before->pressed;
    if (!moved && in->count < CART_EINK_EVENTS) ++in->count;
    in->event[(in->first + in->count - 1u) % CART_EINK_EVENTS] = e;
    in->sys.unlock_fn(in->sys.ctx);
    if (in->sys.wake_host_fn) in->sys.wake_host_fn(in->sys.ctx);
}

bool cart_eink_input_take(cart_eink_input_t *in, cart_eink_event_t *out)
{
    in->sys.lock_fn(in->sys.ctx);
    const bool any = in->count != 0u;
    if (any) {
        *out = in->event[in->first];
        in->first = (in->first + 1u) % CART_EINK_EVENTS;
        --in->count;
    }
    in->sys.unlock_fn(in->sys.ctx);
    return any;
}

uint32_t cart_eink_key(bsp_key_t key)
{
    switch (key) {
    case BSP_KEY_BACK:       return CART_KEY_BACK;
    case BSP_KEY_CONFIRM:    return CART_KEY_SELECT;
    case BSP_KEY_PAGE_PREV:
    case BSP_KEY_COVER_PREV: return CART_KEY_PREV;
    case BSP_KEY_PAGE_NEXT:
    case BSP_KEY_COVER_NEXT: return CART_KEY_NEXT;
    case BSP_KEY_POWER: case BSP_KEY_BOOT: case BSP_KEY_VOL_UP: case BSP_KEY_VOL_DOWN:
    case BSP_KEY_HOME: case BSP_KEY_COVER_HOME: case BSP_KEY_MAX: break;
    }
    return 0u;
}
