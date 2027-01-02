#include "keys_page.h"

#include "cart_text.h"

enum { KEYS = 1, KEY = 2, CHOICE = 3 };
#define NONE UINT32_MAX

/* ---- Service ---- */

static const char *scene_id(const keys_page_t *p) { return p->id[p->scene]; }

static bool ask(const keys_page_t *p, uint16_t op, uint32_t index, uint8_t *resp, size_t *len)
{
    uint8_t req[CART_KEYS_ASK_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    if (op == CART_KEYS_OP_SCENE) cart_wr_u32(&w, index);
    else cart_keys_ask_encode(&w, index, scene_id(p));
    const size_t room = *len;
    return cart_svc_call(p->svc, op, req, w.len, resp, len) == CART_OK && *len <= room;
}

static bool scene(const keys_page_t *p, uint32_t index, cart_keys_scene_t *out)
{
    uint8_t resp[CART_KEYS_SCENE_SIZE];
    size_t len = sizeof(resp);
    return ask(p, CART_KEYS_OP_SCENE, index, resp, &len) && cart_keys_scene_decode(resp, len, out);
}

static bool key(const keys_page_t *p, uint32_t index, cart_keys_key_t *out)
{
    uint8_t resp[CART_KEYS_KEY_SIZE];
    size_t len = sizeof(resp);
    return ask(p, CART_KEYS_OP_KEY, index, resp, &len) && cart_keys_key_decode(resp, len, out);
}

static bool action(const keys_page_t *p, uint32_t index, cart_keys_action_t *out)
{
    uint8_t resp[CART_KEYS_ACTION_SIZE];
    size_t len = sizeof(resp);
    return ask(p, CART_KEYS_OP_ACTION, index, resp, &len) && cart_keys_named_decode(resp, len, &out->id, out->name);
}

static cart_err_t set(const keys_page_t *p, uint8_t to, cart_keys_answer_t *out)
{
    uint8_t req[CART_KEYS_SET_SIZE], resp[CART_KEYS_ANSWER_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_keys_set_encode(&w, scene_id(p), p->key.id, p->press, to);
    size_t len = sizeof(resp);
    const cart_err_t err = cart_svc_call(p->svc, CART_KEYS_OP_SET, req, w.len, resp, &len);
    if (err != CART_OK) return err;
    return len <= sizeof(resp) && cart_keys_named_decode(resp, len, &out->result, out->scene) ? CART_OK : CART_ERR_FAULT;
}

/* ---- Pages ---- */

static uint32_t add(cart_ui_t *ui, uint32_t parent, cart_ui_kind_t kind, const char *text)
{
    const uint32_t id = cart_ui_add(ui, kind, parent);
    if (text) cart_ui_text(ui, id, CART_UI_PROP_TEXT, text);
    return id;
}

static void new_screen(keys_page_t *p, cart_ui_t *ui, uint32_t old, uint8_t page, const char *title)
{
    if (old != 0u) cart_ui_remove(ui, old);
    p->pills = p->line = p->list = p->how[0] = p->how[1] = p->usual = p->sheet = p->sure = p->close = 0u;
    p->page = page;
    p->screen = cart_ui_add(ui, CART_UI_SCREEN, 0u);
    (void)add(ui, p->screen, CART_UI_TOP_BAR, title);
}

static void add_line(keys_page_t *p, cart_ui_t *ui, const char *text)
{
    const uint32_t column = cart_ui_add(ui, CART_UI_COLUMN, p->screen);
    cart_ui_set(ui, column, CART_UI_PROP_PADDING, 18u);
    p->line = add(ui, column, CART_UI_TEXT, text);
}

static void add_list(keys_page_t *p, cart_ui_t *ui)
{
    p->list = cart_ui_add(ui, CART_UI_LIST_VIEW, p->screen);
    cart_ui_set(ui, p->list, CART_UI_PROP_WEIGHT, 1u);
    cart_ui_set(ui, p->list, CART_UI_PROP_ITEM_COUNT, p->count);
    cart_ui_set(ui, p->list, CART_UI_PROP_PAGE_SIZE, KEYS_ROWS);
    if (p->first != 0u && p->first < p->count) cart_ui_set(ui, p->list, CART_UI_PROP_ITEM_INDEX, p->first);
    for (uint32_t i = 0u; i < KEYS_ROWS; ++i) {
        p->row[i] = add(ui, p->list, CART_UI_ROW_BTN, NULL);
        cart_ui_set(ui, p->row[i], CART_UI_PROP_ITEM_INDEX, NONE);
    }
}

static uint32_t add_bar(const keys_page_t *p, cart_ui_t *ui, const char *more)
{
    const uint32_t bar = cart_ui_add(ui, CART_UI_KEY_BAR, p->screen);
    cart_ui_set(ui, add(ui, bar, CART_UI_ROW_BTN, "返回"), CART_UI_PROP_KEY, CART_KEY_BACK);
    return more ? add(ui, bar, CART_UI_ROW_BTN, more) : 0u;
}

static cart_err_t show_keys(keys_page_t *p, cart_ui_t *ui, uint32_t old)
{
    cart_keys_scene_t s;
    cart_keys_key_t k;
    new_screen(p, ui, old, KEYS, "按键");
    cart_text_t t = cart_text(p->text, sizeof(p->text));
    for (p->scenes = 0u; p->scenes < KEYS_SCENES && scene(p, p->scenes, &s); ++p->scenes) {
        memcpy(p->id[p->scenes], s.id, sizeof(s.id));
        if (p->scenes != 0u) cart_text_add(&t, "\n");
        cart_text_add(&t, s.name);
    }
    if (p->scenes > 1u) {
        p->pills = add(ui, p->screen, CART_UI_PILL_GROUP, "场景");
        cart_ui_text(ui, p->pills, CART_UI_PROP_OPTIONS, p->text);
        cart_ui_set(ui, p->pills, CART_UI_PROP_VALUE, p->scene);
    }
    add_line(p, ui, p->scene == 0u ? "点一个键来改它的作用。某个场景里没有单独设置的，都按这里的来。"
                                   : "点一个键来改它在这个场景里的作用，菜单打开时除外。");
    for (p->count = 0u; p->count < 32u && key(p, p->count, &k);) ++p->count;
    p->first = 0u;
    add_list(p, ui);
    p->usual = add_bar(p, ui, "恢复默认");
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

static const char *what(keys_page_t *p, uint32_t press)
{
    cart_text_t t = cart_text(p->text, sizeof(p->text));
    cart_text_add(&t, p->key.does[press]);
    if (p->scene != 0u && p->key.chosen[press] == CART_ACTION_UNSET) cart_text_add(&t, " · 未单独设置");
    return p->text;
}

static cart_err_t show_key(keys_page_t *p, cart_ui_t *ui)
{
    static const char *const how[2] = {"短按", "长按"};
    if (!key(p, p->nth, &p->key)) return show_keys(p, ui, p->screen);
    new_screen(p, ui, p->screen, KEY, p->key.name);
    const bool holds = (p->key.flags & CART_KEYS_HOLDS) != 0u;
    if (!holds) add_line(p, ui, "长按这个键有固定用途，不能改。");
    const uint32_t body = cart_ui_add(ui, CART_UI_COLUMN, p->screen);
    cart_ui_set(ui, body, CART_UI_PROP_WEIGHT, 1u);
    for (uint32_t i = 0u; i < (holds ? 2u : 1u); ++i) {
        p->how[i] = add(ui, body, CART_UI_ROW_BTN, how[i]);
        cart_ui_text(ui, p->how[i], CART_UI_PROP_DETAIL, what(p, i));
    }
    (void)add_bar(p, ui, NULL);
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

static uint8_t now(const keys_page_t *p) { return p->scene != 0u ? p->key.chosen[p->press] : p->key.action[p->press]; }

static cart_err_t show_choice(keys_page_t *p, cart_ui_t *ui, uint8_t press)
{
    cart_keys_action_t a;
    p->press = press;
    p->first = 0u;
    for (p->count = 0u; p->count < 64u && action(p, p->count, &a); ++p->count) {
        if (a.id == now(p)) p->first = p->count / KEYS_ROWS * KEYS_ROWS;
    }
    new_screen(p, ui, p->screen, CHOICE, p->key.name);
    add_line(p, ui, press == CART_KEYS_LONG ? "长按时做什么？" : "短按时做什么？");
    add_list(p, ui);
    (void)add_bar(p, ui, NULL);
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

static cart_err_t show_sheet(keys_page_t *p, cart_ui_t *ui)
{
    p->sheet = add(ui, p->screen, CART_UI_BOTTOM_SHEET, "恢复默认");
    (void)add(ui, p->sheet, CART_UI_TEXT, "所有场景的按键都改回最初的样子。");
    p->sure = add(ui, p->sheet, CART_UI_ROW_BTN, "全部恢复");
    p->close = add(ui, p->sheet, CART_UI_ROW_BTN, "取消");
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

static cart_err_t close_sheet(keys_page_t *p, cart_ui_t *ui)
{
    cart_ui_remove(ui, p->sheet);
    p->sheet = p->sure = p->close = 0u;
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

static void fill_key(keys_page_t *p, cart_ui_t *ui, uint32_t row, const cart_keys_key_t *k)
{
    cart_text_t t = cart_text(p->text, sizeof(p->text));
    cart_text_add(&t, k->does[CART_KEYS_SHORT]);
    if (k->action[CART_KEYS_LONG] != CART_ACTION_NONE) {
        cart_text_add(&t, " · 长按 ");
        cart_text_add(&t, k->does[CART_KEYS_LONG]);
    }
    if ((k->flags & CART_KEYS_FIXED) != 0u) cart_text_add(&t, " · 固定");
    cart_ui_text(ui, row, CART_UI_PROP_TEXT, k->name);
    cart_ui_text(ui, row, CART_UI_PROP_DETAIL, p->text);
}

static cart_err_t fill(keys_page_t *p, cart_ui_t *ui, uint32_t first, uint32_t count)
{
    p->first = first;
    for (uint32_t i = 0u; i < KEYS_ROWS; ++i) {
        cart_keys_key_t k;
        cart_keys_action_t a;
        const bool there = i < count && (p->page == KEYS ? key(p, first + i, &k) : action(p, first + i, &a));
        cart_ui_set(ui, p->row[i], CART_UI_PROP_ITEM_INDEX, there ? first + i : NONE);
        if (!there) continue;
        if (p->page == KEYS) {
            fill_key(p, ui, p->row[i], &k);
            continue;
        }
        p->action[i] = a.id;
        cart_ui_text(ui, p->row[i], CART_UI_PROP_TEXT, a.name);
        cart_ui_text(ui, p->row[i], CART_UI_PROP_DETAIL, a.id == now(p) ? "现在" : "");
    }
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

/* ---- Events ---- */

cart_err_t keys_page_open(keys_page_t *p, cart_ui_t *ui, uint32_t old, const char *where)
{
    cart_keys_scene_t s;
    p->scene = 0u;
    for (uint8_t i = 1u; i < KEYS_SCENES && scene(p, i, &s); ++i) {
        if (strcmp(s.id, where) == 0) p->scene = i;
    }
    return show_keys(p, ui, old);
}

static cart_err_t choose(keys_page_t *p, cart_ui_t *ui, uint8_t to)
{
    cart_keys_answer_t a = {0u, {0}};
    const cart_err_t err = set(p, to, &a);
    if (err == CART_OK && a.result == CART_KEYS_DONE) return show_key(p, ui);
    cart_text_t t = cart_text(p->text, sizeof(p->text));
    if (err != CART_OK) {
        cart_text_add(&t, err == CART_ERR_QUOTA ? "没有改：单独设置的已经太多，请先恢复一些。" : "没有改成功，请再试一次。");
    } else {
        cart_text_add(&t, "没有改：这样“");
        cart_text_add(&t, a.scene);
        cart_text_add(&t, a.result == CART_KEYS_NO_BACK ? "”里就没有“返回”键了。请先把“返回”设给别的键。"
                                                        : "”里就没有“回桌面”键了。请先把“回桌面”设给别的键。");
    }
    cart_ui_text(ui, p->line, CART_UI_PROP_TEXT, p->text);
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

static cart_err_t clicked(keys_page_t *p, cart_ui_t *ui, uint32_t node)
{
    if (node == 0u) return CART_OK;
    if (node == p->usual) return show_sheet(p, ui);
    if (node == p->close) return close_sheet(p, ui);
    if (node == p->sure) {
        uint8_t resp[CART_KEYS_ANSWER_SIZE];
        size_t len = sizeof(resp);
        const cart_err_t err = cart_svc_call(p->svc, CART_KEYS_OP_RESET, NULL, 0u, resp, &len);
        return err == CART_OK ? show_keys(p, ui, p->screen) : err;
    }
    for (uint8_t i = 0u; i < 2u; ++i) {
        if (node == p->how[i]) return show_choice(p, ui, i);
    }
    for (uint32_t i = 0u; p->list != 0u && i < KEYS_ROWS; ++i) {
        if (node != p->row[i]) continue;
        if (p->page == CHOICE) return choose(p, ui, p->action[i]);
        if (!key(p, p->first + i, &p->key) || (p->key.flags & CART_KEYS_FIXED) != 0u) return CART_OK;
        p->nth = p->first + i;
        return show_key(p, ui);
    }
    return CART_OK;
}

static cart_err_t back(keys_page_t *p, cart_ui_t *ui, bool *out_done)
{
    if (p->sheet != 0u) return close_sheet(p, ui);
    if (p->page == CHOICE) return show_key(p, ui);
    if (p->page == KEY) return show_keys(p, ui, p->screen);
    p->page = 0u;
    *out_done = true;
    return CART_OK;
}

cart_err_t keys_page_event(keys_page_t *p, cart_ui_t *ui, const cart_event_t *ev, bool *out_done)
{
    cart_ui_event_t e;
    if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_BACK) return back(p, ui, out_done);
    if (!cart_ui_event_decode(ev, ui->svc_id, &e)) return CART_OK;
    if (e.kind == CART_UI_EV_CLICK) return clicked(p, ui, e.node_id);
    if (e.kind == CART_UI_EV_LIST_REQUEST_RANGE && p->list != 0u && e.node_id == p->list) return fill(p, ui, e.start, e.count);
    if (e.kind == CART_UI_EV_SHEET_DISMISSED && p->sheet != 0u && e.node_id == p->sheet) return close_sheet(p, ui);
    if (e.kind == CART_UI_EV_PILL_SELECTED && p->pills != 0u && e.node_id == p->pills && e.value >= 0 &&
        e.value < (int32_t)p->scenes) {
        p->scene = (uint8_t)e.value;
        return show_keys(p, ui, p->screen);
    }
    return CART_OK;
}
