#include "wifi_page.h"

#include "cart_text.h"

enum { LIST = 1, KEY = 2 };
#define NONE    UINT32_MAX
#define KEY_MIN 8u /* of WPA */

/* ---- Service ---- */

cart_err_t wifi_page_look(wifi_page_t *p)
{
    uint8_t resp[CART_WIFI_INFO_MAX];
    size_t len = sizeof(resp);
    const cart_err_t err = cart_svc_call(p->svc, CART_WIFI_OP_GET, NULL, 0u, resp, &len);
    if (err != CART_OK) return err;
    return len <= sizeof(resp) && cart_wifi_info_decode(resp, len, &p->now) ? CART_OK : CART_ERR_FAULT;
}

static bool network(const wifi_page_t *p, uint32_t index, cart_wifi_info_t *out)
{
    uint8_t req[4], resp[CART_WIFI_INFO_MAX];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, index);
    size_t len = sizeof(resp);
    return cart_svc_call(p->svc, CART_WIFI_OP_LIST, req, w.len, resp, &len) == CART_OK && len <= sizeof(resp) &&
           cart_wifi_info_decode(resp, len, out);
}

static void ask(wifi_page_t *p, uint16_t op, const cart_wr_t *w)
{
    p->op = op;
    p->err = w && w->bad ? CART_ERR_INVALID : cart_svc_start(p->svc, op, w ? w->buf : NULL, w ? w->len : 0u, &p->req);
    if (p->err != CART_OK) p->req = 0u;
}

static void join(wifi_page_t *p, const char *key)
{
    uint8_t req[CART_WIFI_JOIN_MAX];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wifi_join_encode(&w, p->name, key);
    ask(p, CART_WIFI_OP_JOIN, &w);
}

/* ---- Words ---- */

static const char *with_name(wifi_page_t *p, const char *before, const char *name)
{
    cart_text_t t = cart_text(p->text, sizeof(p->text));
    cart_text_add(&t, before);
    cart_text_add(&t, name);
    return p->text;
}

const char *wifi_page_line(wifi_page_t *p)
{
    switch (p->now.what) {
    case CART_WIFI_OFF:        return "关";
    case CART_WIFI_CONNECTING: return "正在连接";
    case CART_WIFI_CONNECTED:  return with_name(p, "已连接 ", p->now.name);
    default:                   return "需要时自动连接";
    }
}

static const char *failure(cart_err_t err)
{
    switch (err) {
    case CART_ERR_DENIED:    return "密码不对";
    case CART_ERR_NOT_FOUND: return "附近没有找到这个网络";
    case CART_ERR_IO:        return "这个网络没有回应，请靠近一些再试";
    case CART_ERR_BUSY:      return "上一步还没有做完，请稍候再试";
    default:                 return "没有成功，请再试一次";
    }
}

static const char *list_line(wifi_page_t *p)
{
    if (p->req != 0u && p->op == CART_WIFI_OP_JOIN) return with_name(p, "正在连接 ", p->name);
    if (p->req != 0u && p->op == CART_WIFI_OP_SCAN) return "正在查找附近的网络…";
    if (p->req != 0u) return "请稍候…";
    if (p->err != CART_OK) return failure(p->err);
    if (p->now.what == CART_WIFI_OFF) return "打开以后，微信读书才能联网。";
    if (p->now.what == CART_WIFI_CONNECTED) return wifi_page_line(p);
    return p->looked && p->count == 0u ? "附近没有找到网络" : "点一个网络来连接，以后会自动使用。";
}

static const char *detail(const wifi_page_t *p, const cart_wifi_info_t *n)
{
    static const char *const how[CART_WIFI_STRENGTH_MAX + 1u] = {"不在附近", "信号弱", "信号中", "信号强", "信号强"};
    if (p->now.what == CART_WIFI_CONNECTED && strcmp(p->now.name, n->name) == 0) return "已连接";
    if ((n->what & CART_WIFI_KEPT) != 0u) return n->strength == 0u ? "已保存 · 不在附近" : "已保存";
    return (n->what & CART_WIFI_LOCKED) != 0u ? how[n->strength] : "不用密码";
}

/* ---- Pages ---- */

static uint32_t add(cart_ui_t *ui, uint32_t parent, cart_ui_kind_t kind, const char *text)
{
    const uint32_t id = cart_ui_add(ui, kind, parent);
    if (text) cart_ui_text(ui, id, CART_UI_PROP_TEXT, text);
    return id;
}

static void new_screen(wifi_page_t *p, cart_ui_t *ui, uint32_t old, uint8_t page, const char *title)
{
    if (old != 0u) cart_ui_remove(ui, old);
    p->sheet = p->join = p->forget = p->close = p->input = p->go = p->sw = p->line = p->list = p->again = 0u;
    p->page = page;
    p->screen = cart_ui_add(ui, CART_UI_SCREEN, 0u);
    (void)add(ui, p->screen, CART_UI_TOP_BAR, title);
}

static void add_line(wifi_page_t *p, cart_ui_t *ui, const char *text)
{
    const uint32_t column = cart_ui_add(ui, CART_UI_COLUMN, p->screen);
    cart_ui_set(ui, column, CART_UI_PROP_PADDING, 18u);
    p->line = add(ui, column, CART_UI_TEXT, text);
}

static uint32_t add_keys(wifi_page_t *p, cart_ui_t *ui, const char *back, const char *go)
{
    const uint32_t bar = cart_ui_add(ui, CART_UI_KEY_BAR, p->screen);
    cart_ui_set(ui, add(ui, bar, CART_UI_ROW_BTN, back), CART_UI_PROP_KEY, CART_KEY_BACK);
    return go ? add(ui, bar, CART_UI_ROW_BTN, go) : 0u;
}

static cart_err_t show_list(wifi_page_t *p, cart_ui_t *ui, uint32_t old)
{
    new_screen(p, ui, old, LIST, "Wi-Fi");
    const bool on = p->now.what != CART_WIFI_OFF;
    p->sw = add(ui, p->screen, CART_UI_SWITCH_ROW, "使用 Wi-Fi");
    cart_ui_set(ui, p->sw, CART_UI_PROP_VALUE, on ? 1u : 0u);
    cart_ui_set(ui, p->sw, CART_UI_PROP_ENABLED, p->req == 0u ? 1u : 0u);
    add_line(p, ui, list_line(p));
    p->list = cart_ui_add(ui, CART_UI_LIST_VIEW, p->screen);
    cart_ui_set(ui, p->list, CART_UI_PROP_WEIGHT, 1u);
    cart_ui_set(ui, p->list, CART_UI_PROP_ITEM_COUNT, on ? p->count : 0u);
    cart_ui_set(ui, p->list, CART_UI_PROP_PAGE_SIZE, WIFI_ROWS);
    if (p->first != 0u && p->first < p->count) cart_ui_set(ui, p->list, CART_UI_PROP_ITEM_INDEX, p->first);
    for (uint32_t i = 0u; i < WIFI_ROWS; ++i) {
        p->row[i] = add(ui, p->list, CART_UI_ROW_BTN, NULL);
        cart_ui_set(ui, p->row[i], CART_UI_PROP_ITEM_INDEX, NONE);
    }
    p->again = add_keys(p, ui, "返回", on ? "重新查找" : NULL);
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

static cart_err_t show_key(wifi_page_t *p, cart_ui_t *ui, const char *said)
{
    new_screen(p, ui, p->screen, KEY, p->name);
    add_line(p, ui, said);
    p->input = cart_ui_add(ui, CART_UI_TEXT_INPUT, p->screen);
    cart_ui_set(ui, p->input, CART_UI_PROP_STYLE, 1u);
    cart_ui_set(ui, p->input, CART_UI_PROP_WEIGHT, 1u);
    cart_ui_text(ui, p->input, CART_UI_PROP_TEXT, p->key);
    p->go = add_keys(p, ui, "取消", "连接");
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

static cart_err_t show_sheet(wifi_page_t *p, cart_ui_t *ui)
{
    p->sheet = add(ui, p->screen, CART_UI_BOTTOM_SHEET, p->name);
    const bool here = p->now.what == CART_WIFI_CONNECTED && strcmp(p->now.name, p->name) == 0;
    p->join = here ? 0u : add(ui, p->sheet, CART_UI_ROW_BTN, "连接");
    p->forget = add(ui, p->sheet, CART_UI_ROW_BTN, "忘记这个网络");
    p->close = add(ui, p->sheet, CART_UI_ROW_BTN, "关闭");
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

static void close_sheet(wifi_page_t *p, cart_ui_t *ui)
{
    if (p->sheet != 0u) cart_ui_remove(ui, p->sheet);
    p->sheet = p->join = p->forget = p->close = 0u;
}

static cart_err_t fill(wifi_page_t *p, cart_ui_t *ui, uint32_t first, uint32_t count)
{
    p->first = first;
    for (uint32_t i = 0u; i < WIFI_ROWS; ++i) {
        cart_wifi_info_t n;
        const bool there = i < count && network(p, first + i, &n);
        cart_ui_set(ui, p->row[i], CART_UI_PROP_ITEM_INDEX, there ? first + i : NONE);
        if (!there) continue;
        cart_ui_text(ui, p->row[i], CART_UI_PROP_TEXT, n.name);
        cart_ui_text(ui, p->row[i], CART_UI_PROP_DETAIL, detail(p, &n));
    }
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

static void count_them(wifi_page_t *p)
{
    cart_wifi_info_t n;
    p->count = 0u;
    while (p->count < 64u && network(p, p->count, &n)) ++p->count;
    if (p->first >= p->count) p->first = 0u;
}

static void search(wifi_page_t *p)
{
    if (p->now.what != CART_WIFI_OFF) ask(p, CART_WIFI_OP_SCAN, NULL);
}

/* ---- Events ---- */

cart_err_t wifi_page_open(wifi_page_t *p, cart_ui_t *ui, uint32_t old)
{
    const cart_err_t err = wifi_page_look(p);
    if (err != CART_OK) return err;
    p->first = 0u;
    if (p->req == 0u) {
        p->err = CART_OK;
        search(p);
    }
    count_them(p);
    return show_list(p, ui, old);
}

static void forget_key(wifi_page_t *p) { memset(p->key, 0, sizeof(p->key)); }

static cart_err_t answered(wifi_page_t *p, cart_ui_t *ui, cart_err_t err)
{
    p->req = 0u;
    p->err = err;
    const cart_err_t seen = wifi_page_look(p);
    if (seen != CART_OK) return seen;
    if (p->op == CART_WIFI_OP_JOIN && p->err == CART_ERR_DENIED && p->page == LIST) return show_key(p, ui, "密码不对，请检查后再试。");
    if (p->op == CART_WIFI_OP_JOIN) forget_key(p);
    if (p->op == CART_WIFI_OP_SCAN) p->looked = true;
    if (p->op == CART_WIFI_OP_SWITCH && p->err == CART_OK && p->page != 0u) search(p);
    count_them(p);
    /* A sheet that is open goes with the page; what it was for may have changed. */
    return p->page == LIST ? show_list(p, ui, p->screen) : CART_OK;
}

static cart_err_t choose(wifi_page_t *p, cart_ui_t *ui, uint32_t index)
{
    cart_wifi_info_t n;
    if (p->req != 0u || !network(p, index, &n)) return CART_OK;
    memcpy(p->name, n.name, sizeof(p->name));
    forget_key(p);
    if ((n.what & CART_WIFI_KEPT) != 0u) return show_sheet(p, ui);
    if ((n.what & CART_WIFI_LOCKED) != 0u) return show_key(p, ui, "请输入这个网络的密码。");
    join(p, "");
    return show_list(p, ui, p->screen);
}

static cart_err_t use_key(wifi_page_t *p, cart_ui_t *ui)
{
    const cart_err_t err = cart_ui_get_text(ui, p->input, p->key, sizeof(p->key));
    if (err != CART_OK) return err;
    const size_t n = strlen(p->key);
    if (n < KEY_MIN || n > CART_WIFI_KEY_MAX) {
        cart_ui_text(ui, p->line, CART_UI_PROP_TEXT, n < KEY_MIN ? "密码至少有 8 个字符。" : "密码最多有 64 个字符。");
        return cart_ui_commit(ui, CART_REFRESH_AUTO);
    }
    join(p, p->key);
    return show_list(p, ui, p->screen);
}

static cart_err_t clicked(wifi_page_t *p, cart_ui_t *ui, uint32_t node)
{
    if (node == 0u) return CART_OK;
    if (node == p->go) return use_key(p, ui);
    if (node == p->again) {
        if (p->req != 0u) return CART_OK;
        p->err = CART_OK;
        search(p);
        return show_list(p, ui, p->screen);
    }
    if (node == p->close) {
        close_sheet(p, ui);
        return cart_ui_commit(ui, CART_REFRESH_AUTO);
    }
    if (node == p->join) {
        join(p, "");
        return show_list(p, ui, p->screen);
    }
    if (node == p->forget) {
        uint8_t req[1u + CART_WIFI_NAME_MAX];
        cart_wr_t w = cart_wr_init(req, sizeof(req));
        cart_wifi_forget_encode(&w, p->name);
        ask(p, CART_WIFI_OP_FORGET, &w);
        return show_list(p, ui, p->screen);
    }
    for (uint32_t i = 0u; i < WIFI_ROWS; ++i) {
        if (p->list != 0u && node == p->row[i]) return choose(p, ui, p->first + i);
    }
    return CART_OK;
}

static cart_err_t turn(wifi_page_t *p, cart_ui_t *ui, bool on)
{
    if (p->req == 0u) {
        uint8_t req[4];
        cart_wr_t w = cart_wr_init(req, sizeof(req));
        cart_wr_u32(&w, on ? 1u : 0u);
        ask(p, CART_WIFI_OP_SWITCH, &w);
    }
    return show_list(p, ui, p->screen);
}

cart_err_t wifi_page_event(wifi_page_t *p, cart_ui_t *ui, const cart_event_t *ev, bool *out_done)
{
    cart_ui_event_t e;
    if (ev->type == CART_EV_ASYNC_DONE && p->req != 0u && ev->arg0 == p->req) return answered(p, ui, (cart_err_t)ev->arg1);
    if (cart_wifi_event_decode(ev, p->svc)) {
        const cart_err_t err = wifi_page_look(p);
        /* While something is under way, its answer draws the page. */
        if (err != CART_OK || p->page != LIST || p->req != 0u) return err;
        cart_ui_text(ui, p->line, CART_UI_PROP_TEXT, list_line(p));
        return p->now.what == CART_WIFI_OFF ? show_list(p, ui, p->screen) : fill(p, ui, p->first, p->count - p->first);
    }
    if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_BACK) {
        if (p->page == KEY) {
            forget_key(p);
            p->err = CART_OK;
            return show_list(p, ui, p->screen);
        }
        if (p->sheet != 0u) {
            close_sheet(p, ui);
            return cart_ui_commit(ui, CART_REFRESH_AUTO);
        }
        p->page = 0u;
        *out_done = true;
        return CART_OK;
    }
    if (!cart_ui_event_decode(ev, ui->svc_id, &e)) return CART_OK;
    switch (e.kind) {
    case CART_UI_EV_LIST_REQUEST_RANGE: return e.node_id == p->list && p->list != 0u ? fill(p, ui, e.start, e.count) : CART_OK;
    case CART_UI_EV_TOGGLE_CHANGED:     return e.node_id == p->sw && p->sw != 0u ? turn(p, ui, e.value != 0) : CART_OK;
    case CART_UI_EV_CLICK:              return clicked(p, ui, e.node_id);
    case CART_UI_EV_SHEET_DISMISSED:
        if (e.node_id != p->sheet) return CART_OK;
        close_sheet(p, ui);
        return cart_ui_commit(ui, CART_REFRESH_AUTO);
    default: return CART_OK;
    }
}
