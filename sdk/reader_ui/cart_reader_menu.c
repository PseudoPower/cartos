#include "cart_reader_menu.h"

#include "cart_text.h"

#define NOT_LOADED UINT32_MAX

static const uint16_t sizes[] = {26u, 32u, 38u, 46u};
static const uint16_t lines[] = {140u, 160u, 190u};
static const uint16_t margins[] = {18u, 36u, 64u};      /* left and right */
static const uint16_t margins_y[] = {24u, 40u, 64u};
static const uint16_t words[] = {0u, 3000u, 5000u, 8000u, 12000u}; /* this many are known */
#define COUNT(list) ((uint32_t)(sizeof(list) / sizeof((list)[0])))

/* The last that is not more, in an ascending list. */
static uint32_t picked(const uint16_t *list, uint32_t count, uint16_t value)
{
    uint32_t i = count - 1u;
    while (i != 0u && list[i] > value) --i;
    return i;
}

static void ask_style(cart_reader_menu_t *m, const cart_reader_ui_t *r)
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
        .font_px = sizes[1], .line_percent = lines[1], .margin_x = margins[1], .margin_y = margins_y[1], .justify = true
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

/* A new sheet in place of the old one, which goes in the same batch. */
static uint32_t open_sheet(cart_reader_menu_t *m, cart_ui_t *ui, uint32_t screen, const char *title)
{
    if (m->sheet != 0u) cart_ui_remove(ui, m->sheet);
    m->list = m->actions = m->contents = m->size = m->line = m->margin = m->words = m->justify = m->full = 0u;
    m->sheet = cart_ui_add(ui, CART_UI_BOTTOM_SHEET, screen);
    cart_ui_text(ui, m->sheet, CART_UI_PROP_TEXT, title);
    return m->sheet;
}

static cart_err_t finish_sheet(cart_reader_menu_t *m, cart_ui_t *ui, uint32_t before)
{
    m->err = cart_ui_commit(ui, CART_REFRESH_AUTO);
    if (m->err != CART_OK) { /* the old sheet, if any, is still there */
        m->sheet = before;
        m->list = m->actions = m->contents = m->size = m->line = m->margin = m->words = m->justify = m->full = 0u;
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
    ask_style(m, r);
    const uint32_t before = m->sheet;
    const uint32_t sheet = open_sheet(m, ui, screen, title);
    m->size = pills(ui, sheet, "字号", "小\n中\n大\n特大", picked(sizes, COUNT(sizes), m->style.font_px));
    m->line = pills(ui, sheet, "行距", "紧凑\n标准\n宽松", picked(lines, COUNT(lines), m->style.line_percent));
    m->margin = pills(ui, sheet, "边距", "窄\n标准\n宽", picked(margins, COUNT(margins), m->style.margin_x));
    if ((r->at.flags & CART_READER_PAGE_ENGLISH) != 0u) {
        m->words = pills(ui, sheet, "生词注释", "关\n3千\n5千\n8千\n1万2",
                         picked(words, COUNT(words), m->style.vocabulary));
    }
    m->justify = toggle(ui, sheet, "两端对齐", m->style.justify);
    bool full;
    if (cart_ui_full_screen(ui, NULL, &full) == CART_OK) m->full = toggle(ui, sheet, "全屏", full);
    m->actions = cart_ui_add(ui, CART_UI_ROW, sheet);
    if (r->toc_entries != 0u) {
        m->contents = cart_ui_add(ui, CART_UI_ROW_BTN, m->actions);
        cart_ui_text(ui, m->contents, CART_UI_PROP_TEXT, "目录");
    }
    return finish_sheet(m, ui, before);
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
    m->sheet = m->list = m->actions = m->contents = m->size = m->line = m->margin = m->words = m->justify = m->full = 0u;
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
    const uint32_t group[4] = {m->size, m->line, m->margin, m->words};
    const uint32_t count[4] = {COUNT(sizes), COUNT(lines), COUNT(margins), COUNT(words)};
    const uint16_t *const list[4] = {sizes, lines, margins, words};
    uint16_t *const style[4] = {&m->style.font_px, &m->style.line_percent, &m->style.margin_x, &m->style.vocabulary};
    for (uint32_t i = 0u; i < 4u; ++i) {
        if (group[i] == 0u || e->node_id != group[i]) continue;
        if (e->kind == CART_UI_EV_PILL_SELECTED && e->value >= 0 && (uint32_t)e->value < count[i]) {
            *style[i] = list[i][e->value];
            if (list[i] == margins) m->style.margin_y = margins_y[e->value];
            m->err = cart_reader_ui_style(r, &m->style);
        }
        return true;
    }
    if (e->node_id == m->justify) {
        if (e->kind == CART_UI_EV_TOGGLE_CHANGED) {
            m->style.justify = e->value != 0;
            m->err = cart_reader_ui_style(r, &m->style);
        }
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
