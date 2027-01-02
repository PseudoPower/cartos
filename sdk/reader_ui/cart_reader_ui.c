#include "cart_reader_ui.h"

#define MAX_TURNS 16

static void drop(cart_handle_t *h)
{
    if (*h != CART_HANDLE_INVALID) (void)cart_handle_drop(*h);
    *h = CART_HANDLE_INVALID;
}

/* A failure without a visible page drops the document and enters FAILED. */
static void fail(cart_reader_ui_t *r, cart_err_t err)
{
    r->err = err;
    r->turns = 0;
    r->has_goal = r->preparing = false;
    if (r->page == CART_HANDLE_INVALID) {
        drop(&r->doc);
        r->status = CART_READER_UI_FAILED;
    }
}

/* The document stays, and so does the wish. */
static void miss(cart_reader_ui_t *r)
{
    r->err = CART_ERR_NOT_FOUND;
    r->turns = 0;
    r->missing = true;
}

static cart_err_t set_surface(const cart_reader_ui_t *r, cart_handle_t surface)
{
    uint8_t batch[28]; /* SET_PROP (16) + COMMIT (12) */
    cart_wr_t w = cart_wr_init(batch, sizeof(batch));
    cart_ui_put_value(&w, r->canvas, CART_UI_PROP_SURFACE, surface);
    cart_ui_put_commit(&w, CART_REFRESH_AUTO);
    if (w.bad) return CART_ERR_OVERFLOW;
    return cart_svc_call(r->ui_svc_id, CART_UI_OP_APPLY_BATCH, batch, w.len, NULL, NULL);
}

/* A service that converts nothing is done. */
static void look_up(cart_reader_ui_t *r, uint32_t chapter)
{
    uint8_t req[8], resp[CART_READER_STATE_SIZE];
    size_t len = sizeof(resp);
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_pair_encode(&w, r->doc, chapter);
    if (cart_svc_call(r->svc_id, CART_READER_OP_GET_STATE, req, w.len, resp, &len) != CART_OK ||
        !cart_reader_state_decode(resp, len, &r->state)) {
        r->state = (cart_reader_state_t){.parts = CART_READER_PARTS};
    }
}

static cart_err_t render(cart_reader_ui_t *r, cart_reader_loc_t where)
{
    if (r->state.parts < CART_READER_PARTS) look_up(r, where.chapter);
    r->preparing = r->state.parts < CART_READER_PARTS && r->state.chapter == CART_READER_CHAPTER_PENDING;
    uint8_t req[CART_READER_RENDER_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    const cart_reader_render_t q = {
        .doc = r->doc, .at = where, .width = r->width, .height = r->height,
        .format = r->format, .hint = CART_REFRESH_AUTO
    };
    cart_reader_render_encode(&w, &q);
    r->asked = where;
    r->missing = false;
    return cart_svc_start(r->svc_id, CART_READER_OP_RENDER, req, w.len, &r->request);
}

/* Nothing else to do: has the next page prepared. Failing costs only time. */
static void look_ahead(cart_reader_ui_t *r)
{
    if (!r->look_ahead || r->request != 0u || r->ahead != 0u || r->status != CART_READER_UI_READY) return;
    r->look_ahead = false;
    if ((r->at.flags & CART_READER_PAGE_LAST) != 0u) return;
    uint8_t req[4];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, r->doc);
    if (cart_svc_start(r->svc_id, CART_READER_OP_PREFETCH, req, w.len, &r->ahead) != CART_OK) r->ahead = 0u;
}

/* Starts the next thing that is waiting, if no page is being made. */
static cart_err_t proceed(cart_reader_ui_t *r)
{
    if (r->request != 0u || r->doc == CART_HANDLE_INVALID || r->status == CART_READER_UI_CONVERTING) return CART_OK;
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
        look_ahead(r);
        return CART_OK;
    }
    const cart_err_t err = render(r, where);
    if (err != CART_OK) fail(r, err);
    return err;
}

static cart_err_t send_style(const cart_reader_ui_t *r)
{
    uint8_t req[CART_READER_STYLE_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_style_encode(&w, r->doc, &r->style);
    return cart_svc_call(r->svc_id, CART_READER_OP_SET_STYLE, req, w.len, NULL, NULL);
}

/* The beginning if the service does not know. */
static void find_place(cart_reader_ui_t *r)
{
    uint8_t req[4], resp[8];
    size_t len = sizeof(resp);
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, r->doc);
    if (cart_svc_call(r->svc_id, CART_READER_OP_GET_PLACE, req, w.len, resp, &len) != CART_OK ||
        !cart_reader_pair_decode(resp, len, &r->goal.chapter, &r->goal.offset)) {
        r->goal = (cart_reader_loc_t){0u, 0u};
    }
}

static void opened(cart_reader_ui_t *r, const cart_event_t *ev)
{
    r->doc = ev->handle;
    if (r->doc == CART_HANDLE_INVALID) {
        fail(r, CART_ERR_FAULT);
        return;
    }
    if (!cart_reader_pair_decode(ev->payload, ev->payload_len, &r->chapters, &r->toc_entries)) {
        r->toc_entries = 0u;
    }
    if (r->styled) (void)send_style(r); /* or it looks as it does at first */
    if (r->resume) find_place(r);
    look_up(r, r->goal.chapter);
    if (r->state.parts < CART_READER_PARTS && r->state.chapter == CART_READER_CHAPTER_PENDING) {
        r->status = CART_READER_UI_CONVERTING;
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
    const cart_err_t err = set_surface(r, fresh);
    if (err != CART_OK) {
        drop(&fresh);
        fail(r, err);
        return;
    }
    const bool back = r->page != CART_HANDLE_INVALID &&
                      (at.start.chapter < r->at.start.chapter ||
                       (at.start.chapter == r->at.start.chapter && at.start.offset < r->at.start.offset));
    const bool same = r->page != CART_HANDLE_INVALID && at.start.chapter == r->at.start.chapter &&
                      at.start.offset == r->at.start.offset && at.next.chapter == r->at.next.chapter &&
                      at.next.offset == r->at.next.offset;
    if (!same) r->look_ahead = !back; /* someone leafing back is not about to turn on */
    drop(&r->page); /* only now: the canvas let go of it */
    r->page = fresh;
    r->at = at;
    r->status = CART_READER_UI_READY;
    (void)proceed(r);
}

cart_err_t cart_reader_ui_open(cart_reader_ui_t *r, const cart_ui_t *ui, uint32_t canvas,
                               uint16_t reader_svc_id, const cart_reader_source_t *source,
                               const cart_reader_loc_t *start)
{
    if (!r || !ui || !source || canvas == 0u) return CART_ERR_INVALID;
    if (r->request != 0u || r->status == CART_READER_UI_OPENING ||
        r->status == CART_READER_UI_READY || r->status == CART_READER_UI_CONVERTING) {
        return CART_ERR_BUSY;
    }
    cart_reader_ui_close(r);
    *r = (cart_reader_ui_t){
        .ui_svc_id = ui->svc_id, .canvas = canvas, .svc_id = reader_svc_id, .has_goal = true,
        .ahead = r->ahead
    };
    r->resume = !start;
    if (start) r->goal = *start;

    cart_ui_metrics_t m;
    cart_err_t err = cart_ui_metrics(ui, &m);
    if (err == CART_OK) err = cart_ui_size(ui, canvas, &r->width, &r->height);
    if (err == CART_OK) {
        r->format = (m.caps & (CART_UI_CAP_GRAY | CART_UI_CAP_COLOR)) != 0u ? CART_PIX_I4 : CART_PIX_I1;
        /* Too long for the stack: behind whatever the builder holds. */
        cart_wr_t w = cart_wr_init(ui->w.buf + ui->w.len, ui->w.cap - ui->w.len);
        cart_reader_source_encode(&w, source);
        err = !w.bad ? cart_svc_start(reader_svc_id, CART_READER_OP_OPEN, w.buf, w.len, &r->request)
                     : cart_reader_source_ok(source) ? CART_ERR_OVERFLOW : CART_ERR_INVALID;
    }
    r->err = err;
    r->status = err == CART_OK ? CART_READER_UI_OPENING : CART_READER_UI_FAILED;
    return err;
}

bool cart_reader_ui_event(cart_reader_ui_t *r, const cart_event_t *ev)
{
    if (!r || !ev) return false;
    if (ev->type == CART_EV_ASYNC_DONE) {
        if (r->ahead != 0u && ev->arg0 == r->ahead) {
            r->ahead = 0u;
            look_ahead(r);
            return true;
        }
        if (r->request == 0u || ev->arg0 != r->request) return false;
        r->request = 0u;
        r->preparing = false;
        if (r->status == CART_READER_UI_CLOSED) { /* answered after close */
            cart_handle_t late = ev->handle;
            drop(&late);
        } else if (ev->arg1 == CART_ERR_NOT_FOUND && r->doc != CART_HANDLE_INVALID) {
            miss(r);
            if (r->has_goal) (void)proceed(r);
        } else if (ev->arg1 != CART_OK) {
            fail(r, (cart_err_t)ev->arg1);
        } else if (r->doc == CART_HANDLE_INVALID) {
            opened(r, ev);
        } else {
            rendered(r, ev);
        }
        return true;
    }
    if (r->doc != CART_HANDLE_INVALID && cart_reader_news_decode(ev, r->svc_id)) {
        look_up(r, r->status == CART_READER_UI_CONVERTING ? r->goal.chapter : r->asked.chapter);
        if (r->state.parts == CART_READER_PARTS) (void)cart_reader_ui_begin(r);
        return true;
    }
    cart_ui_event_t e;
    if (r->status == CART_READER_UI_CLOSED || !cart_ui_event_decode(ev, r->ui_svc_id, &e)) return false;
    if (e.kind == CART_UI_EV_RESIZED) {
        (void)cart_reader_ui_relayout(r); /* or the old page stays */
        return false;
    }
    if (e.node_id != r->canvas || e.kind != CART_UI_EV_SWIPE_PAGE) return false;
    cart_reader_ui_turn(r, (int)e.value);
    return true;
}

void cart_reader_ui_turn(cart_reader_ui_t *r, int dir)
{
    if (!r || r->status != CART_READER_UI_READY) return;
    const int next = (int)r->turns + (dir < 0 ? -1 : 1);
    if (next < -MAX_TURNS || next > MAX_TURNS) return;
    r->turns = (int8_t)next;
    (void)proceed(r);
}

cart_err_t cart_reader_ui_begin(cart_reader_ui_t *r)
{
    if (!r || r->status != CART_READER_UI_CONVERTING) return CART_ERR_INVALID;
    r->status = CART_READER_UI_OPENING;
    return proceed(r);
}

cart_err_t cart_reader_ui_go_to(cart_reader_ui_t *r, cart_reader_loc_t where)
{
    if (!r || r->status == CART_READER_UI_CLOSED || r->status == CART_READER_UI_FAILED) {
        return CART_ERR_INVALID;
    }
    r->goal = where;
    r->has_goal = true;
    r->resume = false;
    r->turns = 0;
    return proceed(r);
}

cart_err_t cart_reader_ui_style(cart_reader_ui_t *r, const cart_reader_style_t *style)
{
    if (!r || !style || (r->status != CART_READER_UI_READY && r->status != CART_READER_UI_OPENING &&
                         r->status != CART_READER_UI_CONVERTING)) {
        return CART_ERR_INVALID;
    }
    r->style = *style;
    r->styled = true;
    if (r->doc == CART_HANDLE_INVALID) return CART_OK;
    const cart_err_t err = send_style(r);
    if (err != CART_OK) return err;
    /* Where the page now shown or under way was asked for. Not its start: that moves
     * back a little with every size, and would not return with the first one. */
    if (!r->has_goal) r->goal = r->asked;
    r->has_goal = true;
    return proceed(r);
}

cart_err_t cart_reader_ui_relayout(cart_reader_ui_t *r)
{
    if (!r || r->status == CART_READER_UI_CLOSED || r->status == CART_READER_UI_FAILED) {
        return CART_ERR_INVALID;
    }
    const cart_ui_t ui = {.svc_id = r->ui_svc_id};
    uint16_t w = 0u, h = 0u;
    const cart_err_t err = cart_ui_size(&ui, r->canvas, &w, &h);
    if (err != CART_OK) return err;
    if (w == r->width && h == r->height) return CART_OK;
    r->width = w;
    r->height = h;
    if (r->doc == CART_HANDLE_INVALID) return CART_OK;
    if (!r->has_goal) r->goal = r->asked;
    r->has_goal = true;
    return proceed(r);
}

void cart_reader_ui_close(cart_reader_ui_t *r)
{
    if (!r || r->status == CART_READER_UI_CLOSED) return;
    if (r->page != CART_HANDLE_INVALID) (void)set_surface(r, CART_HANDLE_INVALID);
    drop(&r->page);
    drop(&r->doc);
    *r = (cart_reader_ui_t){.status = CART_READER_UI_CLOSED, .request = r->request, .ahead = r->ahead};
}
