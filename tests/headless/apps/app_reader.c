#include "app_reader.h"
#include "cart_reader_ui.h"

typedef struct {
    uint16_t         reader_svc;
    uint32_t         title;
    uint32_t         canvas;
    bool             bar_hidden;
    bool             yield_once;
    cart_ui_t        ui;
    cart_reader_ui_t view;
    uint8_t          buf[512];
} state_t;

static cart_err_t open_book(state_t *s)
{
    static const char path[] = "sd:/书.ikb";
    const cart_reader_source_t src = {
        .kind = CART_READER_SOURCE_URI, .uri = (const uint8_t *)path, .uri_len = sizeof(path) - 1u
    };
    return cart_reader_ui_open(&s->view, &s->ui, s->canvas, s->reader_svc, &src, NULL);
}

static cart_err_t show_status(state_t *s)
{
    static const char *const names[] = {"closed", "opening", "ready", "failed"};
    cart_ui_text(&s->ui, s->title, CART_UI_PROP_TEXT,
                 s->view.status == CART_READER_UI_READY && s->view.err != CART_OK
                     ? "ready, last turn failed" : names[s->view.status]);
    return cart_ui_commit(&s->ui, CART_REFRESH_AUTO);
}

static cart_err_t start(state_t *s)
{
    uint16_t ui_svc;
    cart_err_t err = cart_svc_bind(CART_UI_SERVICE, CART_UI_VERSION, &ui_svc);
    if (err == CART_OK) err = cart_svc_bind(CART_READER_SERVICE, CART_READER_VERSION, &s->reader_svc);
    if (err != CART_OK) return err;
    cart_ui_init(&s->ui, ui_svc, s->buf, sizeof(s->buf));
    const uint32_t screen = cart_ui_add(&s->ui, CART_UI_SCREEN, 0u);
    s->title = cart_ui_add(&s->ui, CART_UI_TOP_BAR, screen);
    s->canvas = cart_ui_add(&s->ui, CART_UI_CANVAS, screen);
    err = cart_ui_commit(&s->ui, CART_REFRESH_FULL);
    return err == CART_OK ? open_book(s) : err;
}

static cart_err_t key(state_t *s, uint32_t code)
{
    switch (code) {
    case READER_KEY_STYLE: {
        const cart_reader_style_t style = {.font_px = 32u, .line_percent = 160u, .justify = true};
        return cart_reader_ui_style(&s->view, &style);
    }
    case READER_KEY_LAST_PAGE: {
        uint8_t req[8], resp[8];
        size_t len = sizeof(resp);
        cart_wr_t w = cart_wr_init(req, sizeof(req));
        cart_reader_pair_encode(&w, s->view.doc, CART_READER_PARTS);
        const cart_err_t err = cart_svc_call(s->reader_svc, CART_READER_OP_RESOLVE, req, w.len, resp, &len);
        cart_reader_loc_t at;
        if (err != CART_OK) return err;
        if (!cart_reader_pair_decode(resp, len, &at.chapter, &at.offset)) return CART_ERR_FAULT;
        return cart_reader_ui_go_to(&s->view, at);
    }
    case READER_KEY_CLOSE:
        cart_reader_ui_close(&s->view);
        return CART_OK;
    case READER_KEY_OPEN: {
        const cart_err_t err = open_book(s);
        return err == CART_ERR_BUSY ? CART_OK : err;
    }
    case READER_KEY_TOGGLE_BAR: {
        s->bar_hidden = !s->bar_hidden;
        cart_ui_set(&s->ui, s->title, CART_UI_PROP_VISIBLE, s->bar_hidden ? 0u : 1u);
        const cart_err_t err = cart_ui_commit(&s->ui, CART_REFRESH_AUTO);
        return err == CART_OK ? cart_reader_ui_relayout(&s->view) : err;
    }
    default:
        return CART_ERR_INVALID;
    }
}

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    const bool view_ev = cart_reader_ui_event(&s->view, ev);
    if (!ev) {
        if (!s->yield_once) return CART_APP_WAIT;
        s->yield_once = false;
        cart_ui_text(&s->ui, s->title, CART_UI_PROP_TEXT, "resumed");
        return cart_ui_commit(&s->ui, CART_REFRESH_AUTO) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
    }
    cart_err_t err = CART_OK;
    if (ev->type == CART_EV_APP_START) {
        err = start(s);
    } else if (ev->type == CART_EV_KEY) {
        if (ev->arg0 == READER_KEY_EXIT) return CART_APP_EXIT;
        if (ev->arg0 == READER_KEY_STAGE_CLOSE) {
            cart_ui_text(&s->ui, s->title, CART_UI_PROP_TEXT, "staged");
            cart_reader_ui_close(&s->view);
            return CART_APP_WAIT;
        }
        if (ev->arg0 == READER_KEY_FLUSH_UI) {
            return cart_ui_commit(&s->ui, CART_REFRESH_AUTO) == CART_OK
                       ? CART_APP_WAIT : CART_APP_FAIL;
        }
        if (ev->arg0 == READER_KEY_YIELD_ONCE) {
            s->yield_once = true;
            return CART_APP_MORE;
        }
        err = key(s, ev->arg0);
    } else if (!view_ev) {
        return CART_APP_WAIT;
    }
    if (err == CART_OK) err = show_status(s);
    return err == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
}

const cart_native_app_entry_t app_reader = {sizeof(state_t), on_event};
