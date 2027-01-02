#include "cart_reader_menu.h"

#include "cart_keys_v1.h"
#include "cart_text.h"

#define NOT_LOADED UINT32_MAX

enum { PX_MIN = 16, PX_MAX = 64, PX_STEP = 2, PX_FIRST = 32 };
static const uint16_t lines[] = {140u, 160u, 190u};
static const uint16_t margins[] = {18u, 36u, 64u};      /* left and right */
static const uint16_t margins_y[] = {24u, 40u, 64u};
static const uint16_t words[] = {0u, 3000u, 5000u, 8000u, 12000u}; /* this many are known */
#define COUNT(list) ((uint32_t)(sizeof(list) / sizeof((list)[0])))

static const uint8_t gaps[] = {CART_READER_GAP_NONE, CART_READER_GAP_NORMAL, CART_READER_GAP_WIDE, CART_READER_GAP_WIDER};

static uint32_t picked_gap(uint8_t gap)
{
    uint32_t i = 0u;
    while (i + 1u < COUNT(gaps) && gaps[i] != gap) ++i;
    return i;
}

static const struct {
    uint8_t     tap;
    const char *name;
} taps[CART_READER_TAPS] = {
    {CART_READER_TAP_PREV, "上一页"}, {CART_READER_TAP_MENU, "菜单"}, {CART_READER_TAP_NEXT, "下一页"},
    {CART_READER_TAP_BACK, "返回"}, {CART_READER_TAP_CONTENTS, "目录"}, {CART_READER_TAP_MARKS, "笔记"},
    {CART_READER_TAP_BOOKMARK, "书签"}, {CART_READER_TAP_CLEAN, "刷新屏幕"}, {CART_READER_TAP_NONE, "无"}
};

static const char *tap_name(uint32_t tap)
{
    for (uint32_t i = 0u; i < CART_READER_TAPS; ++i) {
        if (taps[i].tap == tap) return taps[i].name;
    }
    return "";
}

/* As they are at first if the service does not know. */
static void ask_taps(const cart_reader_ui_t *r, uint8_t out[CART_READER_TAPS])
{
    uint8_t resp[CART_READER_TAPS_SIZE];
    size_t len = sizeof(resp);
    if (cart_svc_call(r->svc_id, CART_READER_OP_GET_TAPS, NULL, 0u, resp, &len) == CART_OK &&
        cart_reader_taps_decode(resp, len, out)) {
        return;
    }
    for (uint32_t i = 0u; i < CART_READER_TAPS; ++i) out[i] = taps[i % 3u].tap;
}

static cart_err_t send_taps(const cart_reader_menu_t *m, const cart_reader_ui_t *r)
{
    uint8_t req[CART_READER_TAPS_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_taps_encode(&w, m->taps);
    return cart_svc_call(r->svc_id, CART_READER_OP_SET_TAPS, req, w.len, NULL, NULL);
}

uint32_t cart_reader_menu_tap(const cart_reader_ui_t *r, int32_t x, int32_t y)
{
    uint8_t now[CART_READER_TAPS];
    if (!r || r->width == 0u || r->height == 0u) return CART_READER_TAP_NONE;
    ask_taps(r, now);
    const int32_t col = x < 0 ? 0 : x * 3 / r->width, row = y < 0 ? 0 : y * 3 / r->height;
    return now[(row > 2 ? 2 : row) * 3 + (col > 2 ? 2 : col)];
}

/* The last that is not more, in an ascending list. */
static uint32_t picked(const uint16_t *list, uint32_t count, uint16_t value)
{
    uint32_t i = count - 1u;
    while (i != 0u && list[i] > value) --i;
    return i;
}

void cart_reader_menu_style(cart_reader_menu_t *m, const cart_reader_ui_t *r)
{
    uint8_t req[4], resp[CART_READER_STYLE_SIZE];
    size_t len = sizeof(resp);
    cart_handle_t doc;
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, r->doc);
    if (cart_svc_call(r->svc_id, CART_READER_OP_GET_STYLE, req, w.len, resp, &len) == CART_OK &&
        cart_reader_style_decode(resp, len, &doc, &m->style)) {
        return;
    }
    m->style = (cart_reader_style_t){
        .font_px = PX_FIRST, .line_percent = lines[1], .margin_x = margins[1], .margin_y = margins_y[1], .justify = true
    };
}

static uint32_t pills(cart_ui_t *ui, uint32_t parent, const char *text, const char *options, uint32_t value)
{
    const uint32_t id = cart_ui_add(ui, CART_UI_PILL_GROUP, parent);
    cart_ui_text(ui, id, CART_UI_PROP_TEXT, text);
    cart_ui_text(ui, id, CART_UI_PROP_OPTIONS, options);
    cart_ui_set(ui, id, CART_UI_PROP_VALUE, value);
    return id;
}

static uint32_t toggle(cart_ui_t *ui, uint32_t parent, const char *text, bool on)
{
    const uint32_t id = cart_ui_add(ui, CART_UI_SWITCH_ROW, parent);
    cart_ui_text(ui, id, CART_UI_PROP_TEXT, text);
    cart_ui_set(ui, id, CART_UI_PROP_VALUE, on ? 1u : 0u);
    return id;
}

static void progress(const cart_reader_ui_t *r, cart_text_t *t)
{
    uint8_t req[4], resp[12];
    size_t len = sizeof(resp);
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, r->doc);
    if (cart_svc_call(r->svc_id, CART_READER_OP_GET_PROGRESS, req, w.len, resp, &len) != CART_OK) return;
    cart_rd_t rd = cart_rd_init(resp, len);
    (void)cart_reader_loc_decode(&rd);
    const uint32_t parts = cart_rd_u32(&rd);
    if (!cart_rd_done(&rd)) return;
    cart_text_add(t, "已读 ");
    cart_text_u32(t, parts * 100u / CART_READER_PARTS);
    cart_text_add(t, "%");
}

/* The controls on the sheet. */
static void forget(cart_reader_menu_t *m)
{
    m->list = m->actions = m->contents = m->more = m->size = m->line = m->margin = m->words = m->before = m->after = 0u;
    m->rows = m->gap = m->indent = m->justify = m->pictures = m->full = m->areas = m->keys = m->usual = 0u;
    for (uint32_t i = 0u; i < CART_READER_TAPS; ++i) m->area[i] = 0u;
    m->in_more = false;
}

static uint32_t button(cart_ui_t *ui, uint32_t parent, const char *text)
{
    const uint32_t id = cart_ui_add(ui, CART_UI_ROW_BTN, parent);
    cart_ui_text(ui, id, CART_UI_PROP_TEXT, text);
    return id;
}

static void show_size(const cart_reader_menu_t *m, cart_ui_t *ui)
{
    char text[8];
    cart_text_t t = cart_text(text, sizeof(text));
    cart_text_u32(&t, m->style.font_px);
    cart_ui_text(ui, m->size, CART_UI_PROP_DETAIL, text);
}

/* A new sheet in place of the old one, which goes in the same batch. */
static uint32_t open_sheet(cart_reader_menu_t *m, cart_ui_t *ui, uint32_t screen, const char *title)
{
    if (m->sheet != 0u) cart_ui_remove(ui, m->sheet);
    forget(m);
    m->sheet = cart_ui_add(ui, CART_UI_BOTTOM_SHEET, screen);
    cart_ui_text(ui, m->sheet, CART_UI_PROP_TEXT, title);
    return m->sheet;
}

static cart_err_t finish_sheet(cart_reader_menu_t *m, cart_ui_t *ui, uint32_t before)
{
    m->err = cart_ui_commit(ui, CART_REFRESH_AUTO);
    if (m->err != CART_OK) { /* the old sheet, if any, is still there */
        m->sheet = before;
        forget(m);
    }
    return m->err;
}

cart_err_t cart_reader_menu_show(cart_reader_menu_t *m, cart_ui_t *ui, const cart_reader_ui_t *r,
                                 uint32_t screen)
{
    if (!m || !ui || !r || r->status != CART_READER_UI_READY) return CART_ERR_INVALID;
    char title[24];
    cart_text_t t = cart_text(title, sizeof(title));
    progress(r, &t);
    cart_reader_menu_style(m, r);
    const uint32_t before = m->sheet;
    const uint32_t sheet = open_sheet(m, ui, screen, title);
    m->size = cart_ui_add(ui, CART_UI_STEP_ROW, sheet);
    cart_ui_text(ui, m->size, CART_UI_PROP_TEXT, "字号");
    show_size(m, ui);
    m->line = pills(ui, sheet, "行距", "紧凑\n标准\n宽松", picked(lines, COUNT(lines), m->style.line_percent));
    m->margin = pills(ui, sheet, "边距", "窄\n标准\n宽", picked(margins, COUNT(margins), m->style.margin_x));
    if ((r->at.flags & CART_READER_PAGE_ENGLISH) != 0u) {
        m->words = pills(ui, sheet, "生词注释", "关\n3千\n5千\n8千\n1万2",
                         picked(words, COUNT(words), m->style.vocabulary));
    }
    const uint32_t row = cart_ui_add(ui, CART_UI_ROW, sheet);
    m->before = button(ui, row, "上一章");
    m->after = button(ui, row, "下一章");
    cart_ui_set(ui, m->before, CART_UI_PROP_ENABLED, r->at.start.chapter != 0u ? 1u : 0u);
    cart_ui_set(ui, m->after, CART_UI_PROP_ENABLED, r->at.start.chapter + 1u < r->chapters ? 1u : 0u);
    m->more = button(ui, row, "更多");
    m->actions = cart_ui_add(ui, CART_UI_ROW, sheet);
    if (r->toc_entries != 0u) m->contents = button(ui, m->actions, "目录");
    return finish_sheet(m, ui, before);
}

cart_err_t cart_reader_menu_more(cart_reader_menu_t *m, cart_ui_t *ui, const cart_reader_ui_t *r,
                                 uint32_t screen)
{
    if (!m || !ui || !r || r->status != CART_READER_UI_READY) return CART_ERR_INVALID;
    cart_reader_menu_style(m, r);
    const uint32_t before = m->sheet;
    const uint32_t sheet = open_sheet(m, ui, screen, "更多");
    m->gap = pills(ui, sheet, "段距", "无\n标准\n宽松\n特宽", picked_gap(m->style.gap));
    m->indent = toggle(ui, sheet, "首行缩进", !m->style.flush);
    m->justify = toggle(ui, sheet, "两端对齐", m->style.justify);
    m->pictures = toggle(ui, sheet, "显示插图", !m->style.no_pictures);
    bool full;
    if (cart_ui_full_screen(ui, NULL, &full) == CART_OK) m->full = toggle(ui, sheet, "全屏", full);
    m->rows = cart_ui_add(ui, CART_UI_COLUMN, sheet);
    m->actions = cart_ui_add(ui, CART_UI_ROW, sheet);
    cart_ui_metrics_t metrics;
    if (cart_ui_metrics(ui, &metrics) == CART_OK && (metrics.caps & (uint32_t)CART_UI_CAP_TOUCH) != 0u) {
        m->areas = button(ui, m->actions, "九宫格");
    }
    uint16_t keys; /* there only where keys can be changed, which the settings do */
    if (cart_svc_bind(CART_KEYS_SERVICE, CART_KEYS_VERSION, &keys) == CART_OK) m->keys = button(ui, m->actions, "按键");
    const cart_err_t err = finish_sheet(m, ui, before);
    m->in_more = err == CART_OK;
    return err;
}

/* The page in ninths, or what one of them can do. */
static cart_err_t show_areas(cart_reader_menu_t *m, cart_ui_t *ui, uint32_t screen, uint8_t chosen)
{
    const uint32_t before = m->sheet;
    const uint32_t sheet = open_sheet(m, ui, screen, chosen != 0u ? "点这里时" : "九宫格");
    uint32_t row = 0u;
    m->chosen = chosen;
    if (chosen == 0u) cart_ui_text(ui, cart_ui_add(ui, CART_UI_TEXT, sheet), CART_UI_PROP_TEXT, "书页分成九格，点一格可以改它的作用。");
    for (uint32_t i = 0u; i < CART_READER_TAPS; ++i) {
        if (i % 3u == 0u) row = cart_ui_add(ui, CART_UI_ROW, sheet);
        m->area[i] = button(ui, row, chosen != 0u ? taps[i].name : tap_name(m->taps[i]));
    }
    if (chosen == 0u) m->usual = button(ui, cart_ui_add(ui, CART_UI_ROW, sheet), "恢复默认");
    return finish_sheet(m, ui, before);
}

static cart_err_t choose_area(cart_reader_menu_t *m, cart_ui_t *ui, const cart_reader_ui_t *r, uint32_t screen, uint32_t i)
{
    if (m->chosen == 0u) return show_areas(m, ui, screen, (uint8_t)(i + 1u));
    uint8_t *tap = &m->taps[m->chosen - 1u];
    const uint8_t was = *tap;
    *tap = taps[i].tap;
    if (send_taps(m, r) == CART_OK) return show_areas(m, ui, screen, 0u);
    *tap = was;
    cart_ui_text(ui, m->sheet, CART_UI_PROP_TEXT, "至少要留一格打开菜单");
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

cart_err_t cart_reader_menu_contents(cart_reader_menu_t *m, cart_ui_t *ui, const cart_reader_ui_t *r,
                                     uint32_t screen)
{
    if (!m || !ui || !r || r->status != CART_READER_UI_READY || r->toc_entries == 0u) return CART_ERR_INVALID;
    const uint32_t before = m->sheet;
    const uint32_t sheet = open_sheet(m, ui, screen, "目录");
    m->list = cart_ui_add(ui, CART_UI_LIST_VIEW, sheet);
    cart_ui_set(ui, m->list, CART_UI_PROP_ITEM_COUNT, r->toc_entries);
    cart_ui_set(ui, m->list, CART_UI_PROP_PAGE_SIZE, CART_READER_MENU_ROWS);
    for (uint32_t i = 0u; i < CART_READER_MENU_ROWS; ++i) { /* out of sight until loaded */
        m->row[i] = cart_ui_add(ui, CART_UI_ROW_BTN, m->list);
        cart_ui_set(ui, m->row[i], CART_UI_PROP_ITEM_INDEX, NOT_LOADED);
        m->at[i].chapter = NOT_LOADED;
    }
    m->want_count = 0u;
    return finish_sheet(m, ui, before);
}

void cart_reader_menu_hide(cart_reader_menu_t *m, cart_ui_t *ui)
{
    if (!m || m->sheet == 0u) return;
    cart_ui_remove(ui, m->sheet);
    m->err = cart_ui_commit(ui, CART_REFRESH_AUTO);
    if (m->err != CART_OK) return;
    m->sheet = 0u;
    forget(m);
}

/* One request at a time; the list only ever needs its latest range. */
static void ask(cart_reader_menu_t *m, const cart_reader_ui_t *r)
{
    if (m->request != 0u || m->list == 0u || m->want_count == 0u) return;
    uint8_t req[CART_READER_TOC_REQ_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    const cart_reader_toc_req_t q = {
        .doc = r->doc, .offset = m->want,
        .limit = (uint16_t)(m->want_count < CART_READER_MENU_ROWS ? m->want_count : CART_READER_MENU_ROWS)
    };
    cart_reader_toc_req_encode(&w, &q);
    m->asked = m->want;
    m->want_count = 0u;
    m->err = cart_svc_start(r->svc_id, CART_READER_OP_GET_TOC, req, w.len, &m->request);
    if (m->err != CART_OK) m->request = 0u;
}

static cart_err_t show_entry(cart_reader_menu_t *m, cart_ui_t *ui, const cart_reader_ui_t *r,
                             cart_handle_t blob, uint32_t i)
{
    uint8_t raw[CART_READER_TOC_SIZE];
    size_t len = sizeof(raw);
    cart_err_t err = cart_blob_read(blob, i * CART_READER_TOC_SIZE, raw, &len, NULL);
    if (err != CART_OK) return err;
    cart_rd_t rd = cart_rd_init(raw, len);
    cart_reader_toc_t e;
    if (!cart_reader_toc_decode(&rd, &e)) return CART_ERR_FAULT;
    char title[CART_READER_TITLE_MAX + 12u];
    cart_text_t t = cart_text(title, sizeof(title));
    for (uint32_t k = 0u; k < e.level && k < 3u; ++k) cart_text_add(&t, "　");
    cart_text_add(&t, e.title);
    cart_ui_set(ui, m->row[i], CART_UI_PROP_ITEM_INDEX, m->asked + i);
    cart_ui_text(ui, m->row[i], CART_UI_PROP_TEXT, title);
    cart_ui_text(ui, m->row[i], CART_UI_PROP_DETAIL, e.at.chapter == r->at.start.chapter ? "本章"
                 : e.state == CART_READER_CHAPTER_FAILED ? "转换失败" : "");
    m->at[i] = e.at;
    return CART_OK;
}

static void arrived(cart_reader_menu_t *m, cart_ui_t *ui, const cart_reader_ui_t *r, const cart_event_t *ev)
{
    cart_reader_toc_head_t h = {0};
    m->request = 0u;
    if (ev->arg1 != CART_OK) m->err = (cart_err_t)ev->arg1;
    /* Still of use: same contents shown, and no other page asked for. */
    if (ev->arg1 == CART_OK && m->list != 0u && m->want_count == 0u) {
        m->err = cart_reader_toc_head_decode(ev->payload, ev->payload_len, &h) ? CART_OK : CART_ERR_FAULT;
        for (uint32_t i = 0u; i < CART_READER_MENU_ROWS && m->err == CART_OK; ++i) {
            m->at[i].chapter = NOT_LOADED;
            if (i < h.count) m->err = show_entry(m, ui, r, ev->handle, i);
            else cart_ui_set(ui, m->row[i], CART_UI_PROP_ITEM_INDEX, NOT_LOADED);
        }
        const cart_err_t err = cart_ui_commit(ui, CART_REFRESH_AUTO);
        if (m->err == CART_OK) m->err = err;
    }
    if (ev->handle != CART_HANDLE_INVALID) (void)cart_handle_drop(ev->handle);
    ask(m, r);
}

static bool choose(cart_reader_menu_t *m, cart_ui_t *ui, cart_reader_ui_t *r, uint32_t screen,
                   const cart_ui_event_t *e)
{
    const uint32_t group[3] = {m->line, m->margin, m->words};
    const uint32_t count[3] = {COUNT(lines), COUNT(margins), COUNT(words)};
    const uint16_t *const list[3] = {lines, margins, words};
    uint16_t *const style[3] = {&m->style.line_percent, &m->style.margin_x, &m->style.vocabulary};
    const bool click = e->kind == CART_UI_EV_CLICK;
    if (e->node_id == 0u) return false;
    if (e->node_id == m->size) {
        const int32_t px = m->style.font_px + (e->value < 0 ? -PX_STEP : PX_STEP);
        if (e->kind != CART_UI_EV_STEP || px < PX_MIN || px > PX_MAX) return true;
        m->style.font_px = (uint16_t)px;
        show_size(m, ui);
        m->err = cart_ui_commit(ui, CART_REFRESH_AUTO);
        const cart_err_t err = cart_reader_ui_style(r, &m->style);
        if (err != CART_OK) m->err = err;
        return true;
    }
    for (uint32_t i = 0u; i < 3u; ++i) {
        if (group[i] == 0u || e->node_id != group[i]) continue;
        if (e->kind == CART_UI_EV_PILL_SELECTED && e->value >= 0 && (uint32_t)e->value < count[i]) {
            *style[i] = list[i][e->value];
            if (list[i] == margins) m->style.margin_y = margins_y[e->value];
            m->err = cart_reader_ui_style(r, &m->style);
        }
        return true;
    }
    if (e->node_id == m->gap) {
        if (e->kind == CART_UI_EV_PILL_SELECTED && e->value >= 0 && (uint32_t)e->value < COUNT(gaps)) {
            m->style.gap = gaps[e->value];
            m->err = cart_reader_ui_style(r, &m->style);
        }
        return true;
    }
    if (e->node_id == m->justify || e->node_id == m->indent || e->node_id == m->pictures) {
        if (e->kind == CART_UI_EV_TOGGLE_CHANGED) {
            if (e->node_id == m->justify) m->style.justify = e->value != 0;
            else if (e->node_id == m->indent) m->style.flush = e->value == 0;
            else m->style.no_pictures = e->value == 0;
            m->err = cart_reader_ui_style(r, &m->style);
        }
        return true;
    }
    if (e->node_id == m->before || e->node_id == m->after) {
        if (!click) return true;
        const cart_reader_loc_t where = {r->at.start.chapter + (e->node_id == m->after ? 1u : UINT32_MAX), 0u};
        cart_reader_menu_hide(m, ui);
        m->err = cart_reader_ui_go_to(r, where);
        return true;
    }
    if (e->node_id == m->more) {
        if (click) (void)cart_reader_menu_more(m, ui, r, screen);
        return true;
    }
    if (e->node_id == m->areas) {
        if (click) {
            ask_taps(r, m->taps);
            (void)show_areas(m, ui, screen, 0u);
        }
        return true;
    }
    if (e->node_id == m->keys) {
        if (click) m->err = cart_launch_app("settings", (const uint8_t *)"keys reading", 12u);
        return true;
    }
    if (e->node_id == m->usual) {
        if (!click) return true;
        for (uint32_t i = 0u; i < CART_READER_TAPS; ++i) m->taps[i] = taps[i % 3u].tap;
        m->err = send_taps(m, r);
        (void)show_areas(m, ui, screen, 0u);
        return true;
    }
    for (uint32_t i = 0u; i < CART_READER_TAPS; ++i) {
        if (e->node_id != m->area[i]) continue;
        if (click) (void)choose_area(m, ui, r, screen, i);
        return true;
    }
    if (e->node_id == m->full) {
        bool on = e->value != 0; /* the page follows when the host says RESIZED */
        if (e->kind == CART_UI_EV_TOGGLE_CHANGED) m->err = cart_ui_full_screen(ui, &on, &on);
        return true;
    }
    if (e->node_id == m->contents) {
        if (e->kind == CART_UI_EV_CLICK) (void)cart_reader_menu_contents(m, ui, r, screen);
        return true;
    }
    if (e->node_id == m->list) {
        if (e->kind == CART_UI_EV_LIST_REQUEST_RANGE) {
            m->want = e->start;
            m->want_count = e->count;
            ask(m, r);
        }
        return true;
    }
    for (uint32_t i = 0u; m->list != 0u && i < CART_READER_MENU_ROWS; ++i) {
        if (e->node_id != m->row[i]) continue;
        if (e->kind == CART_UI_EV_CLICK && m->at[i].chapter != NOT_LOADED) {
            const cart_reader_loc_t where = m->at[i];
            cart_reader_menu_hide(m, ui);
            m->err = cart_reader_ui_go_to(r, where);
        }
        return true;
    }
    return false;
}

bool cart_reader_menu_event(cart_reader_menu_t *m, cart_ui_t *ui, cart_reader_ui_t *r, uint32_t screen,
                            const cart_event_t *ev)
{
    if (!m || !ui || !r || !ev) return false;
    if (ev->type == CART_EV_ASYNC_DONE) {
        if (m->request == 0u || ev->arg0 != m->request) return false;
        arrived(m, ui, r, ev);
        return true;
    }
    if (m->sheet == 0u) return false;
    if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_BACK) {
        cart_reader_menu_hide(m, ui);
        return true;
    }
    cart_ui_event_t e;
    if (!cart_ui_event_decode(ev, ui->svc_id, &e)) return false;
    if (e.node_id == m->sheet) {
        if (e.kind == CART_UI_EV_SHEET_DISMISSED) cart_reader_menu_hide(m, ui);
        return true;
    }
    return choose(m, ui, r, screen, &e);
}
