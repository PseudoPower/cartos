/* One book on the whole screen. Its path comes with the start, "book.ikb" if
 * none does. Tapping the middle brings up the menu. */
#include "cart_reader_menu.h"
#include "cart_text.h"

typedef struct {
    uint16_t           reader;
    uint32_t           screen;
    uint32_t           canvas;
    uint32_t           leave; /* row in the menu or on the failure card */
    uint32_t           card;  /* failure, 0 = none */
    cart_ui_t          ui;
    cart_reader_ui_t   view;
    cart_reader_menu_t menu;
    char               path[CART_LAUNCH_ARGS_MAX + 1u];
    char               line[160];
    uint8_t            batch[2048];
} state_t;

static const char *explain(const state_t *s)
{
    switch (s->view.err) {
    case CART_ERR_NOT_FOUND: return "找不到这本书";
    case CART_ERR_DENIED:    return "不允许打开这个位置";
    case CART_ERR_FAULT:     return "文件已损坏，或者不是电子书";
    case CART_ERR_VERSION:   return "这本书的格式太新，需要更新系统";
    case CART_ERR_NOMEM:
    case CART_ERR_QUOTA:     return "内存不足，无法打开这本书";
    default:                 return "读取失败";
    }
}

static cart_err_t show_failure(state_t *s)
{
    cart_ui_t *ui = &s->ui;
    cart_reader_menu_hide(&s->menu, ui);
    cart_text_t t = cart_text(s->line, sizeof(s->line));
    cart_text_add(&t, explain(s));
    cart_text_add(&t, "\n");
    cart_text_add(&t, s->path);
    s->card = cart_ui_add(ui, CART_UI_MODAL_CARD, s->screen);
    cart_ui_text(ui, s->card, CART_UI_PROP_TEXT, "无法打开");
    cart_ui_text(ui, cart_ui_add(ui, CART_UI_TEXT, s->card), CART_UI_PROP_TEXT, s->line);
    s->leave = cart_ui_add(ui, CART_UI_ROW_BTN, s->card);
    cart_ui_text(ui, s->leave, CART_UI_PROP_TEXT, "退出");
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

static cart_err_t start(state_t *s, const cart_event_t *ev)
{
    cart_text_t t = cart_text(s->path, sizeof(s->path));
    if (ev->payload_len == 0u) {
        cart_text_add(&t, "book.ikb");
    } else {
        memcpy(s->path, ev->payload, ev->payload_len); /* one byte longer and zeroed */
    }
    uint16_t ui_svc = 0u;
    cart_err_t err = cart_svc_bind(CART_UI_SERVICE, CART_UI_VERSION, &ui_svc);
    if (err == CART_OK) err = cart_svc_bind(CART_READER_SERVICE, CART_READER_VERSION, &s->reader);
    if (err != CART_OK) return err;
    cart_ui_init(&s->ui, ui_svc, s->batch, sizeof(s->batch));
    s->screen = cart_ui_add(&s->ui, CART_UI_SCREEN, 0u);
    s->canvas = cart_ui_add(&s->ui, CART_UI_CANVAS, s->screen);
    err = cart_ui_commit(&s->ui, CART_REFRESH_AUTO);
    if (err != CART_OK) return err;
    const cart_reader_source_t source = {
        .kind = CART_READER_SOURCE_URI, .uri = (const uint8_t *)s->path, .uri_len = (uint16_t)strlen(s->path)
    };
    err = cart_reader_ui_open(&s->view, &s->ui, s->canvas, s->reader, &source, NULL);
    return err == CART_OK ? CART_OK : show_failure(s);
}

/* A menu that cannot be shown, for want of memory say, is not worth stopping. */
static void show_menu(state_t *s)
{
    if (s->menu.sheet != 0u ||
        cart_reader_menu_show(&s->menu, &s->ui, &s->view, s->screen) != CART_OK) {
        return;
    }
    s->leave = cart_ui_add(&s->ui, CART_UI_ROW_BTN, s->menu.sheet);
    cart_ui_text(&s->ui, s->leave, CART_UI_PROP_TEXT, "退出阅读");
    (void)cart_ui_commit(&s->ui, CART_REFRESH_AUTO);
}

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev) return CART_APP_WAIT;
    if (ev->type == CART_EV_APP_START) return start(s, ev) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;

    cart_ui_event_t e;
    const bool touch = cart_ui_event_decode(ev, s->ui.svc_id, &e);
    if (touch && e.kind == CART_UI_EV_CLICK && e.node_id == s->leave) return CART_APP_EXIT;
    if (touch && s->card != 0u && e.node_id == s->card) return CART_APP_EXIT;

    if (cart_reader_menu_event(&s->menu, &s->ui, &s->view, s->screen, ev)) return CART_APP_WAIT;
    if (cart_reader_ui_event(&s->view, ev)) {
        if (s->view.status != CART_READER_UI_FAILED || s->card != 0u) return CART_APP_WAIT;
        return show_failure(s) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
    }
    if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_BACK) return CART_APP_EXIT;
    if ((ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_MENU) ||
        (touch && e.kind == CART_UI_EV_CLICK && e.node_id == s->canvas)) {
        show_menu(s);
    }
    return CART_APP_WAIT;
}

const cart_app_entry_t app_inkbook_reader = {sizeof(state_t), on_event};
