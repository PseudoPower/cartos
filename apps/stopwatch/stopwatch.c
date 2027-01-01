/* A stopwatch, and the smallest example of an application to install from a
 * card: it needs little memory and works on every screen. */
#include "cart_text.h"
#include "cart_timer_v1.h"
#include "cart_ui.h"

typedef struct {
    uint16_t  timer;
    bool      running;
    uint32_t  time, go, reset; /* nodes */
    uint64_t  since;           /* ms, while it runs */
    uint32_t  before;          /* ms, of earlier runs */
    cart_ui_t ui;
    char      line[16];
    uint8_t   batch[1024];
} state_t;

static cart_err_t now(const state_t *s, uint64_t *ms)
{
    uint8_t buf[CART_TIMER_NOW_SIZE];
    size_t len = sizeof(buf);
    const cart_err_t err = cart_svc_call(s->timer, CART_TIMER_OP_NOW_MS, NULL, 0u, buf, &len);
    if (err != CART_OK) return err;
    return cart_timer_now_decode(buf, len, ms) ? CART_OK : CART_ERR_FAULT;
}

static cart_err_t show(state_t *s, cart_refresh_hint_t how)
{
    uint32_t ms = s->before;
    if (s->running) {
        uint64_t at;
        const cart_err_t err = now(s, &at);
        if (err != CART_OK) return err;
        ms += (uint32_t)(at - s->since);
    }
    cart_text_t t = cart_text(s->line, sizeof(s->line));
    cart_text_time(&t, ms);
    cart_ui_text(&s->ui, s->time, CART_UI_PROP_DETAIL, s->line);
    cart_ui_text(&s->ui, s->go, CART_UI_PROP_TEXT, s->running ? "暂停" : ms != 0u ? "继续" : "开始");
    return cart_ui_commit(&s->ui, how);
}

/* From now on, or not any more. */
static cart_err_t run(state_t *s, bool on)
{
    uint64_t at;
    cart_err_t err = now(s, &at);
    if (err != CART_OK) return err;
    uint8_t req[CART_TIMER_SET_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    if (on) cart_timer_set_encode(&w, &(cart_timer_set_t){1u, 1000u, CART_TIMER_FLAG_REPEAT});
    else cart_timer_cancel_encode(&w, 1u);
    err = cart_svc_call(s->timer, on ? CART_TIMER_OP_SET : CART_TIMER_OP_CANCEL, req, w.len, NULL, NULL);
    if (err != CART_OK) return err;
    if (s->running) s->before += (uint32_t)(at - s->since);
    s->since = at;
    s->running = on;
    return CART_OK;
}

static uint32_t add_key(cart_ui_t *ui, uint32_t bar, const char *text, uint32_t key)
{
    const uint32_t id = cart_ui_add(ui, CART_UI_ROW_BTN, bar);
    cart_ui_text(ui, id, CART_UI_PROP_TEXT, text);
    cart_ui_set(ui, id, CART_UI_PROP_KEY, key);
    return id;
}

static cart_err_t start(state_t *s)
{
    uint16_t ui_svc = 0u;
    cart_err_t err = cart_svc_bind(CART_UI_SERVICE, CART_UI_VERSION, &ui_svc);
    if (err == CART_OK) err = cart_svc_bind(CART_TIMER_SERVICE, CART_TIMER_VERSION, &s->timer);
    if (err != CART_OK) return err;
    cart_ui_t *ui = &s->ui;
    cart_ui_init(ui, ui_svc, s->batch, sizeof(s->batch));
    const uint32_t screen = cart_ui_add(ui, CART_UI_SCREEN, 0u);
    cart_ui_text(ui, cart_ui_add(ui, CART_UI_TOP_BAR, screen), CART_UI_PROP_TEXT, "秒表");
    const uint32_t body = cart_ui_add(ui, CART_UI_COLUMN, screen);
    cart_ui_set(ui, body, CART_UI_PROP_WEIGHT, 1u);
    s->time = cart_ui_add(ui, CART_UI_ROW_BTN, body); /* starts and stops as well */
    cart_ui_text(ui, s->time, CART_UI_PROP_TEXT, "已计时");
    const uint32_t bar = cart_ui_add(ui, CART_UI_KEY_BAR, screen);
    (void)add_key(ui, bar, "返回", CART_KEY_BACK);
    (void)cart_ui_add(ui, CART_UI_ROW_BTN, bar);
    s->go = add_key(ui, bar, "开始", 0u);
    (void)cart_ui_add(ui, CART_UI_ROW_BTN, bar);
    s->reset = add_key(ui, bar, "归零", 0u);
    return show(s, CART_REFRESH_AUTO);
}

static cart_err_t toggle(state_t *s)
{
    const cart_err_t err = run(s, !s->running);
    return err == CART_OK ? show(s, CART_REFRESH_FAST) : err;
}

static cart_err_t zero(state_t *s)
{
    const cart_err_t err = run(s, false);
    s->before = 0u;
    return err == CART_OK ? show(s, CART_REFRESH_AUTO) : err;
}

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev) return CART_APP_WAIT;
    cart_err_t err = CART_OK;
    cart_ui_event_t e;
    uint32_t id, count;
    if (ev->type == CART_EV_APP_START) err = start(s);
    else if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_BACK) return CART_APP_EXIT;
    else if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_MENU) err = toggle(s);
    else if (cart_timer_event_decode(ev, s->timer, &id, &count)) err = show(s, CART_REFRESH_FAST);
    else if (cart_ui_event_decode(ev, s->ui.svc_id, &e) && e.kind == CART_UI_EV_CLICK) {
        if (e.node_id == s->go || e.node_id == s->time) err = toggle(s);
        else if (e.node_id == s->reset) err = zero(s);
    }
    return err == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
}

const cart_app_entry_t app_stopwatch = {sizeof(state_t), on_event};
