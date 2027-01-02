/* Books on the card, and one of them on the whole screen, unless the person wants
 * to see the host's bar. A path may come with
 * the start; then there is only that book. Tapping the middle of a page brings
 * up the menu. */
#include "cart_file_picker.h"
#include "cart_reader_menu.h"
#include "cart_text.h"

#define TYPES "ikb" /* what the reader service opens */

typedef struct {
    uint16_t           reader;
    bool               alone;   /* came with a path: leaving the book is leaving */
    bool               waiting; /* until the book before is let go of */
    bool               bar;     /* the host has one */
    uint32_t           screen;
    uint32_t           canvas; /* 0 = the list is in front */
    uint32_t           leave;  /* row in the menu or on the failure card */
    uint32_t           card;   /* failure, 0 = none */
    cart_ui_t          ui;
    cart_picker_t      files;
    cart_reader_ui_t   view;
    cart_reader_menu_t menu;
    char               path[CART_PICKER_PATH_CAP];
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

static cart_err_t show_card(state_t *s, const char *text)
{
    cart_ui_t *ui = &s->ui;
    cart_ui_set(ui, s->screen, CART_UI_PROP_PAGE_KEYS, 0u);
    s->card = cart_ui_add(ui, CART_UI_MODAL_CARD, s->screen);
    cart_ui_text(ui, s->card, CART_UI_PROP_TEXT, "无法打开");
    cart_ui_text(ui, cart_ui_add(ui, CART_UI_TEXT, s->card), CART_UI_PROP_TEXT, text);
    s->leave = cart_ui_add(ui, CART_UI_ROW_BTN, s->card);
    cart_ui_text(ui, s->leave, CART_UI_PROP_TEXT, s->alone ? "退出" : "返回");
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

static cart_err_t show_failure(state_t *s)
{
    cart_reader_menu_hide(&s->menu, &s->ui);
    cart_text_t t = cart_text(s->line, sizeof(s->line));
    cart_text_add(&t, explain(s));
    cart_text_add(&t, "\n");
    cart_text_add(&t, cart_path_name(s->path));
    return show_card(s, s->line);
}

/* The canvas is there. */
static cart_err_t open_view(state_t *s)
{
    const cart_reader_source_t source = {
        .kind = CART_READER_SOURCE_URI, .uri = (const uint8_t *)s->path, .uri_len = (uint16_t)strlen(s->path)
    };
    const cart_err_t err = cart_reader_ui_open(&s->view, &s->ui, s->canvas, s->reader, &source, NULL);
    s->waiting = err == CART_ERR_BUSY;
    if (s->waiting) return CART_OK;
    if (err != CART_OK) return show_failure(s);
    cart_reader_menu_restyle(&s->menu, &s->view);
    return CART_OK;
}

static void set_full(state_t *s, cart_ui_full_t full)
{
    if (s->bar) cart_ui_set(&s->ui, s->screen, CART_UI_PROP_FULL_SCREEN, full);
}

static cart_err_t open_book(state_t *s)
{
    set_full(s, CART_UI_FULL_FIRST);
    cart_ui_set(&s->ui, s->screen, CART_UI_PROP_PAGE_KEYS, 1u);
    cart_picker_remove(&s->files, &s->ui);
    s->canvas = cart_ui_add(&s->ui, CART_UI_CANVAS, s->screen);
    const cart_err_t err = cart_ui_commit(&s->ui, CART_REFRESH_AUTO);
    return err == CART_OK ? open_view(s) : err;
}

/* At the book read last. */
static cart_err_t show_files(state_t *s)
{
    cart_reader_menu_hide(&s->menu, &s->ui);
    cart_reader_ui_close(&s->view);
    if (s->card != 0u) cart_ui_remove(&s->ui, s->card);
    if (s->canvas != 0u) cart_ui_remove(&s->ui, s->canvas);
    s->card = s->canvas = s->leave = 0u;
    s->waiting = false;
    set_full(s, CART_UI_FULL_NEVER);
    cart_ui_set(&s->ui, s->screen, CART_UI_PROP_PAGE_KEYS, 0u);
    cart_picker_mark(&s->files, &s->ui, s->path);
    cart_picker_open(&s->files, s->path);
    cart_picker_page(&s->files, &s->ui, s->screen, "阅读");
    return cart_ui_commit(&s->ui, CART_REFRESH_AUTO);
}

static cart_err_t start(state_t *s, const cart_event_t *ev)
{
    uint16_t ui_svc = 0u;
    cart_err_t err = cart_svc_bind(CART_UI_SERVICE, CART_UI_VERSION, &ui_svc);
    if (err == CART_OK) err = cart_svc_bind(CART_READER_SERVICE, CART_READER_VERSION, &s->reader);
    if (err != CART_OK) return err;
    cart_ui_init(&s->ui, ui_svc, s->batch, sizeof(s->batch));
    cart_ui_metrics_t m;
    s->bar = cart_ui_metrics(&s->ui, &m) == CART_OK && (m.caps & (uint32_t)CART_UI_CAP_STATUS_BAR) != 0u;
    s->screen = cart_ui_add(&s->ui, CART_UI_SCREEN, 0u);
    memcpy(s->path, ev->payload, ev->payload_len); /* zeroed behind it */
    s->alone = ev->payload_len != 0u;
    if (s->alone) return open_book(s);
    s->files.endings = true;
    if (cart_picker_init(&s->files, TYPES, CART_PICKER_ROWS)) {
        cart_text_t t = cart_text(s->path, sizeof(s->path));
        cart_text_add(&t, "books/"); /* the top if there is no such folder */
        return show_files(s);
    }
    s->alone = true;
    return show_card(s, "这台设备不能列出文件");
}

static cart_app_result_t leave(state_t *s)
{
    if (s->alone) return CART_APP_EXIT;
    return show_files(s) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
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

static cart_app_result_t choosing(state_t *s, const cart_event_t *ev)
{
    cart_err_t err = CART_OK;
    switch (cart_picker_event(&s->files, &s->ui, ev)) {
    case CART_PICKER_FAILED: return CART_APP_FAIL;
    case CART_PICKER_PICKED:
        memcpy(s->path, s->files.path, sizeof(s->path));
        err = open_book(s);
        break;
    case CART_PICKER_MOVED:
        err = cart_ui_commit(&s->ui, CART_REFRESH_AUTO);
        break;
    case CART_PICKER_DONE: break;
    case CART_PICKER_NONE:
        if (ev->type != CART_EV_KEY || ev->arg0 != CART_KEY_BACK) break;
        if (!cart_picker_up(&s->files, &s->ui)) return CART_APP_EXIT;
        err = cart_ui_commit(&s->ui, CART_REFRESH_AUTO);
        break;
    }
    return err == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
}

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev) return CART_APP_WAIT;
    if (ev->type == CART_EV_APP_START) return start(s, ev) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;

    cart_ui_event_t e;
    const bool touch = cart_ui_event_decode(ev, s->ui.svc_id, &e);
    if (touch && e.kind == CART_UI_EV_CLICK && s->leave != 0u && e.node_id == s->leave) return leave(s);
    if (touch && s->card != 0u && e.node_id == s->card) return leave(s);

    if (cart_reader_menu_event(&s->menu, &s->ui, &s->view, s->screen, ev)) return CART_APP_WAIT;
    if (cart_reader_ui_event(&s->view, ev)) {
        cart_err_t err = CART_OK;
        if (s->waiting) err = open_view(s);
        else if (s->view.status == CART_READER_UI_FAILED && s->card == 0u) err = show_failure(s);
        return err == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
    }
    if (s->canvas == 0u && s->card == 0u) return choosing(s, ev);
    if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_BACK) return leave(s);
    if ((ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_MENU) ||
        (touch && e.kind == CART_UI_EV_CLICK && e.node_id == s->canvas)) {
        show_menu(s);
    }
    return CART_APP_WAIT;
}

const cart_app_entry_t app_inkbook_reader = {sizeof(state_t), on_event};
