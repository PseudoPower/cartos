#include "cart_reader_ui.h"

#define MAX_TURNS 16

static void drop(cart_handle_t *h)
{
    if (*h != CART_HANDLE_INVALID) (void)cart_handle_drop(*h);
    *h = CART_HANDLE_INVALID;
}

/* A failure leaves the current page up, if there is one. */
static void fail(cart_reader_ui_t *r, cart_err_t err)
{
    r->err = err;
    r->turns = 0;
    r->has_goal = false;
    if (r->page == CART_HANDLE_INVALID) r->status = CART_READER_UI_FAILED;
}

static cart_err_t render(cart_reader_ui_t *r, cart_reader_loc_t where)
{
    uint8_t req[CART_READER_RENDER_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    const cart_reader_render_t q = {
        .doc = r->doc, .at = where, .width = r->width, .height = r->height,
        .format = r->format, .hint = CART_REFRESH_AUTO
    };
    cart_reader_render_encode(&w, &q);
    r->asked = where;
    return cart_svc_start(r->svc_id, CART_READER_OP_RENDER, req, w.len, &r->request);
}

/* Starts the next thing that is waiting, if nothing is in flight. */
static cart_err_t proceed(cart_reader_ui_t *r)
{
    if (r->request != 0u || r->doc == CART_HANDLE_INVALID) return CART_OK;
    cart_reader_loc_t where;
    if (r->has_goal) {
        where = r->goal;
        r->has_goal = false;
    } else if (r->turns > 0 && (r->at.flags & CART_READER_PAGE_LAST) == 0u) {
        where = r->at.next;
        --r->turns;
    } else if (r->turns < 0 && (r->at.flags & CART_READER_PAGE_FIRST) == 0u) {
        where = r->at.prev;
        ++r->turns;
    } else {
        r->turns = 0;
        return CART_OK;
    }
    const cart_err_t err = render(r, where);
    if (err != CART_OK) fail(r, err);
    return err;
}

static void opened(cart_reader_ui_t *r, const cart_event_t *ev)
{
    r->doc = ev->handle;
    if (r->doc == CART_HANDLE_INVALID) {
        fail(r, CART_ERR_FAULT);
        return;
    }
    (void)proceed(r);
}

static void rendered(cart_reader_ui_t *r, const cart_event_t *ev)
{
    cart_handle_t fresh = ev->handle;
    cart_reader_page_t at;
    if (fresh == CART_HANDLE_INVALID ||
        !cart_reader_page_decode(ev->payload, ev->payload_len, &at)) {
        drop(&fresh);
        fail(r, CART_ERR_FAULT);
        return;
    }
    cart_ui_set(r->ui, r->canvas, CART_UI_PROP_SURFACE, fresh);
    const cart_err_t err = cart_ui_commit(r->ui, CART_REFRESH_AUTO);
    if (err != CART_OK) {
        drop(&fresh);
        fail(r, err);
        return;
    }
    drop(&r->page); /* only now: the canvas let go of it */
    r->page = fresh;
    r->at = at;
    r->status = CART_READER_UI_READY;
    (void)proceed(r);
}

cart_err_t cart_reader_ui_open(cart_reader_ui_t *r, cart_ui_t *ui, uint32_t canvas,
                               uint16_t reader_svc_id, const cart_reader_source_t *source,
                               const cart_reader_loc_t *start)
{
    if (r->request != 0u || r->status == CART_READER_UI_OPENING ||
        r->status == CART_READER_UI_READY) {
        return CART_ERR_BUSY;
    }
    cart_reader_ui_close(r); /* a failed one may still hold its document */
    *r = (cart_reader_ui_t){.ui = ui, .canvas = canvas, .svc_id = reader_svc_id, .has_goal = true};
    if (start) r->goal = *start;

    cart_ui_metrics_t m;
    cart_err_t err = cart_ui_metrics(ui, &m);
    if (err == CART_OK) {
        r->width = m.width;
        r->height = m.height;
        r->format = (m.caps & (CART_UI_CAP_GRAY | CART_UI_CAP_COLOR)) != 0u ? CART_PIX_I4 : CART_PIX_I1;
        uint8_t req[8u + CART_READER_URI_MAX / 2u]; /* keeps the guest stack small */
        cart_wr_t w = cart_wr_init(req, sizeof(req));
        cart_reader_source_encode(&w, source);
        err = !w.bad ? cart_svc_start(reader_svc_id, CART_READER_OP_OPEN, req, w.len, &r->request)
                     : cart_reader_source_ok(source) ? CART_ERR_OVERFLOW : CART_ERR_INVALID;
    }
    r->err = err;
    r->status = err == CART_OK ? CART_READER_UI_OPENING : CART_READER_UI_FAILED;
    return err;
}

bool cart_reader_ui_event(cart_reader_ui_t *r, const cart_event_t *ev)
{
    if (ev->type == CART_EV_ASYNC_DONE) {
        if (r->request == 0u || ev->arg0 != r->request) return false;
        r->request = 0u;
        if (r->status == CART_READER_UI_CLOSED) { /* answered after close */
            cart_handle_t late = ev->handle;
            drop(&late);
        } else if (ev->arg1 != CART_OK) {
            fail(r, (cart_err_t)ev->arg1);
        } else if (r->doc == CART_HANDLE_INVALID) {
            opened(r, ev);
        } else {
            rendered(r, ev);
        }
        return true;
    }
    cart_ui_event_t e;
    if (r->status == CART_READER_UI_CLOSED || !cart_ui_event_decode(ev, r->ui->svc_id, &e) || e.node_id != r->canvas ||
        e.kind != CART_UI_EV_SWIPE_PAGE) {
        return false;
    }
    if (r->status == CART_READER_UI_READY && r->turns < MAX_TURNS && r->turns > -MAX_TURNS) {
        r->turns = (int8_t)(r->turns + e.value);
        (void)proceed(r);
    }
    return true;
}

cart_err_t cart_reader_ui_go_to(cart_reader_ui_t *r, cart_reader_loc_t where)
{
    if (r->status == CART_READER_UI_CLOSED || r->status == CART_READER_UI_FAILED) return CART_ERR_INVALID;
    r->goal = where;
    r->has_goal = true;
    r->turns = 0;
    return proceed(r);
}

cart_err_t cart_reader_ui_style(cart_reader_ui_t *r, const cart_reader_style_t *style)
{
    if (r->status != CART_READER_UI_READY) return CART_ERR_INVALID;
    uint8_t req[CART_READER_STYLE_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_style_encode(&w, r->doc, style);
    const cart_err_t err = cart_svc_call(r->svc_id, CART_READER_OP_SET_STYLE, req, w.len, NULL, NULL);
    if (err != CART_OK) return err;
    /* Stay on course: a turn already under way must not be undone. */
    if (!r->has_goal) r->goal = r->request != 0u ? r->asked : r->at.start;
    r->has_goal = true;
    return proceed(r);
}

void cart_reader_ui_close(cart_reader_ui_t *r)
{
    if (r->status == CART_READER_UI_CLOSED) return;
    if (r->page != CART_HANDLE_INVALID) {
        cart_ui_set(r->ui, r->canvas, CART_UI_PROP_SURFACE, CART_HANDLE_INVALID);
        (void)cart_ui_commit(r->ui, CART_REFRESH_AUTO);
    }
    drop(&r->page);
    drop(&r->doc);
    *r = (cart_reader_ui_t){.status = CART_READER_UI_CLOSED, .request = r->request};
}
