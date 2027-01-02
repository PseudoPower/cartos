#include "cart_reader_marks.h"

#include "cart_text.h"

enum { IDLE = 0, HOLDING /* the finger that selects is still down */, SELECTED, CHANGING /* a mark */, WRITING, LISTING, WORD };
enum { NOTHING = 0 /* no longer wanted */, LOOK, SELECT, CLEAR, NOTE, MARK, UNMARK, BOOKMARK, COUNT, ROWS, LOOKUP, LEARN };

static const char *const styles[4] = {"实线", "虚线", "波浪", "反白"};

static cart_err_t start(cart_reader_marks_t *m, const cart_reader_ui_t *r, uint8_t what, uint16_t op,
                        const cart_wr_t *w)
{
    m->err = w->bad ? CART_ERR_OVERFLOW : cart_svc_start(r->svc_id, op, w->buf, w->len, &m->request);
    if (m->err != CART_OK) m->request = 0u;
    m->what = m->err == CART_OK ? what : (uint8_t)NOTHING;
    return m->err;
}

static cart_err_t start_pair(cart_reader_marks_t *m, const cart_reader_ui_t *r, uint8_t what, uint16_t op, uint32_t v)
{
    uint8_t req[8];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_pair_encode(&w, r->doc, v);
    return start(m, r, what, op, &w);
}

static cart_err_t start_select(cart_reader_marks_t *m, const cart_reader_ui_t *r, uint8_t what,
                               cart_reader_select_t how, int16_t x, int16_t y)
{
    uint8_t req[CART_READER_SELECT_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_select_encode(&w, r->doc, how, x, y);
    return start(m, r, what, CART_READER_OP_SELECT, &w);
}

/* mark 0: what is selected. Too long for the stack: behind whatever the builder holds. */
static cart_err_t start_mark(cart_reader_marks_t *m, const cart_ui_t *ui, const cart_reader_ui_t *r, uint16_t style,
                             bool note)
{
    if (m->request != 0u) return CART_ERR_BUSY;
    cart_wr_t w = cart_wr_init(ui->w.buf + ui->w.len, ui->w.cap - ui->w.len);
    const cart_reader_mark_req_t q = {
        .doc = r->doc, .mark = m->mark, .style = style, .note = (const uint8_t *)m->text,
        .note_len = note ? (uint16_t)strlen(m->text) : CART_READER_KEEP
    };
    cart_reader_mark_req_encode(&w, &q);
    return start(m, r, MARK, CART_READER_OP_MARK, &w);
}

static cart_err_t start_word(cart_reader_marks_t *m, const cart_reader_ui_t *r, uint8_t what, uint16_t op,
                             const cart_reader_lookup_t *q)
{
    uint8_t req[CART_READER_LOOKUP_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_lookup_encode(&w, q);
    return start(m, r, what, op, &w);
}

static void start_lookup(cart_reader_marks_t *m, const cart_reader_ui_t *r, uint16_t index)
{
    const cart_reader_lookup_t q = {.doc = r->doc, .at = m->from, .length = m->length, .index = index};
    if (m->mode != WORD) m->entry = q; /* until another is on the card */
    m->svc_id = r->svc_id;
    (void)start_word(m, r, LOOKUP, CART_READER_OP_LOOKUP, &q);
}

static void ask_rows(cart_reader_marks_t *m, const cart_reader_ui_t *r, uint8_t what)
{
    uint8_t req[CART_READER_TOC_REQ_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    m->asked = m->want;
    m->want_count = 0u;
    const cart_reader_toc_req_t q = {.doc = r->doc, .offset = m->asked, .limit = CART_READER_MARKS_ROWS};
    cart_reader_toc_req_encode(&w, &q);
    (void)start(m, r, what, CART_READER_OP_GET_MARKS, &w);
}

/* ---- What is on the screen ---- */

static uint32_t button(cart_ui_t *ui, uint32_t parent, const char *text)
{
    const uint32_t id = cart_ui_add(ui, CART_UI_ROW_BTN, parent);
    cart_ui_text(ui, id, CART_UI_PROP_TEXT, text);
    return id;
}

static void follow_finger(const cart_reader_marks_t *m, cart_ui_t *ui, bool always)
{
    if (!m->touch) return;
    cart_ui_set(ui, m->canvas, CART_UI_PROP_TOUCH, always ? 2u : 1u);
}

/* In the batch under way. */
static void take_sheet(cart_reader_marks_t *m, cart_ui_t *ui)
{
    if (m->sheet != 0u) cart_ui_remove(ui, m->sheet);
    for (uint32_t i = 0u; i < 4u; ++i) m->button[i] = 0u;
    m->sheet = m->pills = m->write = m->remove = m->save = m->cancel = m->input = m->list = 0u;
    m->look_up = m->know = m->unknown = m->choice[0] = m->choice[1] = 0u;
}

static void commit(cart_reader_marks_t *m, cart_ui_t *ui)
{
    const cart_err_t err = cart_ui_commit(ui, CART_REFRESH_AUTO);
    if (err != CART_OK) m->err = err;
}

/* Back to the page alone. */
static void put_away(cart_reader_marks_t *m, cart_ui_t *ui)
{
    const bool seen = m->sheet != 0u || m->mode != IDLE;
    take_sheet(m, ui);
    if (seen) {
        follow_finger(m, ui, false);
        commit(m, ui);
    }
    m->clear = m->clear || m->mode == HOLDING || m->mode == SELECTED ||
               ((m->mode == WRITING || m->mode == WORD) && m->mark == 0u);
    if (m->mode == WORD && m->state != m->was) { /* what was chosen last counts */
        m->learn = m->entry;
        m->learn.state = m->state;
    }
    if (m->mode == WORD && m->what == LOOKUP) m->what = NOTHING;
    m->state = m->was = 0u;
    m->spared = false;
    m->mode = IDLE;
    m->mark = m->length = 0u;
    m->grab = m->extend = m->lifted = false;
}

static uint32_t new_sheet(cart_reader_marks_t *m, cart_ui_t *ui, uint32_t screen, uint32_t style, const char *title)
{
    take_sheet(m, ui);
    m->sheet = cart_ui_add(ui, CART_UI_BOTTOM_SHEET, screen);
    if (style != 0u) cart_ui_set(ui, m->sheet, CART_UI_PROP_STYLE, style);
    cart_ui_text(ui, m->sheet, CART_UI_PROP_TEXT, title);
    return m->sheet;
}

/* A panel keeps clear of what it is for. */
static uint32_t new_panel(cart_reader_marks_t *m, cart_ui_t *ui, const cart_reader_ui_t *r, uint32_t screen)
{
    m->above = m->bottom > r->height / 3u * 2u && m->top > r->height / 3u;
    return new_sheet(m, ui, screen, m->above ? 2u : 1u, "");
}

static void offer_styles(cart_reader_marks_t *m, cart_ui_t *ui, const cart_reader_ui_t *r, uint32_t screen)
{
    const uint32_t panel = new_panel(m, ui, r, screen);
    uint32_t row = cart_ui_add(ui, CART_UI_ROW, panel);
    if (m->word) {
        m->look_up = button(ui, row, "查词");
        m->write = button(ui, row, "笔记");
        row = cart_ui_add(ui, CART_UI_ROW, panel);
    }
    for (uint32_t i = 0u; i < 4u; ++i) m->button[i] = button(ui, row, styles[i]);
    if (!m->word) m->write = button(ui, row, "笔记");
    follow_finger(m, ui, true);
    commit(m, ui);
    m->mode = SELECTED;
    m->mark = 0u;
    m->text[0] = '\0';
    m->too_long = false;
}

/* At most this many bytes of it, in whole characters. */
static void add_some(cart_ui_t *ui, uint32_t parent, const char *text, size_t most)
{
    if (text[0] == '\0') return;
    const uint32_t id = cart_ui_add(ui, CART_UI_TEXT, parent);
    size_t n = strlen(text);
    if (n <= most) {
        cart_ui_put_text(&ui->w, id, CART_UI_PROP_TEXT, text, n);
        return;
    }
    n = most;
    while (n != 0u && ((uint8_t)text[n] & 0xC0u) == 0x80u) --n;
    const size_t len = n + 3u;
    if (len > CART_UI_TEXT_MAX) {
        ui->w.bad = true;
        return;
    }
    const size_t pad = (4u - len % 4u) % 4u;
    cart_ui_put_head(&ui->w, CART_UI_SET_PROP, 12u + len + pad, id);
    cart_wr_u16(&ui->w, (uint16_t)CART_UI_PROP_TEXT);
    cart_wr_u16(&ui->w, (uint16_t)len);
    cart_wr_bytes(&ui->w, text, n);
    cart_wr_bytes(&ui->w, "…", 3u);
    cart_wr_zero(&ui->w, pad);
}

static void offer_changes(cart_reader_marks_t *m, cart_ui_t *ui, const cart_reader_ui_t *r, uint32_t screen)
{
    const uint32_t panel = new_panel(m, ui, r, screen);
    add_some(ui, panel, m->text, 252u); /* the rest when it is opened */
    if (!m->bare) {
        m->pills = cart_ui_add(ui, CART_UI_PILL_GROUP, panel);
        cart_ui_text(ui, m->pills, CART_UI_PROP_OPTIONS, "实线\n虚线\n波浪\n反白");
        cart_ui_set(ui, m->pills, CART_UI_PROP_VALUE, m->style);
    }
    const uint32_t row = cart_ui_add(ui, CART_UI_ROW, panel);
    if (!m->bare && (m->touch || m->too_long)) m->write = button(ui, row, m->text[0] == '\0' ? "写笔记" : m->too_long ? "看笔记" : "改笔记");
    m->remove = button(ui, row, "删除");
    follow_finger(m, ui, false);
    commit(m, ui);
    m->mode = CHANGING;
}

/* A part of what the blob holds, in whole characters. */
static const char *read_part_to(char *dst, size_t cap, cart_handle_t blob, uint32_t *at, uint16_t n)
{
    size_t len = n < cap - 1u ? n : cap - 1u;
    if (len != 0u && cart_blob_read(blob, *at, (uint8_t *)dst, &len, NULL) != CART_OK) len = 0u;
    while (len != 0u && !cart_utf8_valid((const uint8_t *)dst, len)) --len;
    dst[len] = '\0';
    *at += n;
    return dst;
}

static const char *read_part(cart_reader_marks_t *m, cart_handle_t blob, uint32_t *at, uint16_t n)
{
    return read_part_to(m->text, sizeof(m->text), blob, at, n);
}

/* What the word may be, when there is more than one. */
static void offer_entries(cart_reader_marks_t *m, cart_ui_t *ui, uint32_t panel, uint32_t count)
{
    const bool narrow = count == 4u || (count == 3u && strlen(m->text) > 30u);
    const uint32_t each = narrow ? 2u : count;
    char *from = m->text;
    for (uint32_t i = 0u; i < 2u && i * each < count; ++i) {
        char *end = from;
        for (uint32_t k = 0u; *end != '\0' && (*end != '\n' || ++k < each);) ++end;
        const bool more = *end != '\0';
        *end = '\0';
        m->choice[i] = cart_ui_add(ui, CART_UI_PILL_GROUP, panel);
        cart_ui_text(ui, m->choice[i], CART_UI_PROP_OPTIONS, from);
        cart_ui_set(ui, m->choice[i], CART_UI_PROP_VALUE, m->entry.index / each == i ? m->entry.index % each : each);
        from = end + (more ? 1u : 0u);
    }
    m->each = (uint8_t)each;
}

static const char *unknown_label(const cart_reader_marks_t *m)
{
    return m->state == CART_READER_WORD_UNKNOWN ? "已标为不认识" : "标为不认识";
}

static void add_head(cart_reader_marks_t *m, cart_ui_t *ui, uint32_t panel, const cart_event_t *ev,
                     const cart_reader_word_t *w, uint32_t *at)
{
    enum { HEAD = 260u };
    cart_text_t t = cart_text(m->text, HEAD);
    cart_text_add(&t, read_part_to(m->text + HEAD, sizeof(m->text) - HEAD, ev->handle, at, w->word_len));
    if (w->phonetic_len != 0u) {
        cart_text_add(&t, "  /");
        cart_text_add(&t, read_part_to(m->text + HEAD, sizeof(m->text) - HEAD, ev->handle, at, w->phonetic_len));
        cart_text_add(&t, "/");
    }
    add_some(ui, panel, m->text, 200u);
}

static void open_word(cart_reader_marks_t *m, cart_ui_t *ui, const cart_reader_ui_t *r, uint32_t screen,
                      const cart_event_t *ev, const cart_reader_word_t *w)
{
    const uint32_t panel = new_panel(m, ui, r, screen);
    uint32_t at = 0u;
    m->state = m->was = w->state;
    m->entry.index = w->index;
    if (w->count != 0u) {
        (void)read_part(m, ev->handle, &at, w->names_len);
        if (w->count > 1u) offer_entries(m, ui, panel, w->count);
        add_head(m, ui, panel, ev, w, &at);
        add_some(ui, panel, read_part(m, ev->handle, &at, w->meaning_len), 480u);
        add_some(ui, panel, read_part(m, ev->handle, &at, w->definition_len), 360u);
    } else {
        add_some(ui, panel, "字典里没有这个词", 64u);
    }
    const uint32_t row = cart_ui_add(ui, CART_UI_ROW, panel);
    if (w->count != 0u && w->state != CART_READER_WORD_FIXED) {
        /* Looked up, so not known, unless the person has said otherwise. */
        if (m->was == CART_READER_WORD_UNMARKED && !m->spared) m->state = CART_READER_WORD_UNKNOWN;
        m->unknown = button(ui, row, unknown_label(m));
        if (m->was != CART_READER_WORD_KNOWN) m->know = button(ui, row, "认识了");
    }
    m->cancel = button(ui, row, "关闭");
    follow_finger(m, ui, false);
    commit(m, ui);
    m->mode = WORD;
}

/* Marks it, or takes back what looking it up has done. */
static void toggle_unknown(cart_reader_marks_t *m, cart_ui_t *ui)
{
    const bool on = m->state != CART_READER_WORD_UNKNOWN;
    m->state = on ? CART_READER_WORD_UNKNOWN
               : m->was == CART_READER_WORD_UNKNOWN ? CART_READER_WORD_UNMARKED : m->was;
    m->spared = !on;
    cart_ui_text(ui, m->unknown, CART_UI_PROP_TEXT, unknown_label(m));
    commit(m, ui);
}

static bool choose_entry(cart_reader_marks_t *m, const cart_reader_ui_t *r, const cart_ui_event_t *e)
{
    for (uint32_t i = 0u; i < 2u; ++i) {
        if (m->choice[i] == 0u || e->node_id != m->choice[i]) continue;
        const uint32_t index = i * m->each + (uint32_t)e->value;
        if (e->kind == CART_UI_EV_PILL_SELECTED && m->request == 0u && e->value >= 0 && index < CART_READER_ENTRIES) {
            start_lookup(m, r, (uint16_t)index);
        }
        return true;
    }
    return false;
}

static void open_note(cart_reader_marks_t *m, cart_ui_t *ui, uint32_t screen)
{
    const uint32_t sheet = new_sheet(m, ui, screen, 0u, m->too_long ? "笔记（太长，在这里只能看开头）" : "笔记");
    const uint32_t row = cart_ui_add(ui, CART_UI_ROW, sheet);
    m->cancel = button(ui, row, m->too_long ? "关闭" : "取消");
    if (m->too_long) {
        cart_ui_text(ui, cart_ui_add(ui, CART_UI_TEXT, sheet), CART_UI_PROP_TEXT, m->text);
    } else {
        m->save = button(ui, row, "保存");
        m->input = cart_ui_add(ui, CART_UI_TEXT_INPUT, sheet);
        cart_ui_text(ui, m->input, CART_UI_PROP_TEXT, m->text);
    }
    m->mode = WRITING;
    m->err = cart_ui_commit(ui, CART_REFRESH_AUTO);
}

static void open_list(cart_reader_marks_t *m, cart_ui_t *ui, uint32_t screen)
{
    const uint32_t sheet = new_sheet(m, ui, screen, 0u, "笔记和书签");
    if (m->total == 0u) {
        cart_ui_text(ui, cart_ui_add(ui, CART_UI_TEXT, sheet), CART_UI_PROP_TEXT,
                     "这本书里还没有笔记。\n在书页上长按文字，就可以划线、写笔记。");
    } else {
        m->list = cart_ui_add(ui, CART_UI_LIST_VIEW, sheet);
        cart_ui_set(ui, m->list, CART_UI_PROP_ITEM_COUNT, m->total);
        cart_ui_set(ui, m->list, CART_UI_PROP_PAGE_SIZE, CART_READER_MARKS_ROWS);
        for (uint32_t i = 0u; i < CART_READER_MARKS_ROWS; ++i) { /* out of sight until loaded */
            m->row[i] = cart_ui_add(ui, CART_UI_ROW_BTN, m->list);
            cart_ui_set(ui, m->row[i], CART_UI_PROP_ITEM_INDEX, UINT32_MAX);
            m->id[i] = 0u;
        }
    }
    m->mode = LISTING;
    commit(m, ui);
}

/* ---- Answers ---- */

static void refresh(const cart_reader_marks_t *m, cart_reader_ui_t *r)
{
    (void)m;
    if (r->status == CART_READER_UI_READY && r->request == 0u && !r->has_goal) (void)cart_reader_ui_go_to(r, r->at.start);
    else if (r->status == CART_READER_UI_READY && !r->has_goal && r->turns == 0) (void)cart_reader_ui_go_to(r, r->asked);
}

static void show_marks(cart_reader_marks_t *m, const cart_reader_ui_t *r)
{
    m->want = 0u;
    if (m->request == 0u) ask_rows(m, r, COUNT);
}

static void switch_bookmark(cart_reader_marks_t *m, const cart_reader_ui_t *r)
{
    if (m->request == 0u) (void)start_pair(m, r, BOOKMARK, CART_READER_OP_BOOKMARK, m->marked ? 0u : 1u);
}

/* What a tap stands for, or a key. */
static cart_reader_marks_result_t do_action(cart_reader_marks_t *m, cart_ui_t *ui, cart_reader_ui_t *r,
                                            cart_reader_menu_t *menu, uint32_t screen, uint32_t action)
{
    switch (action) {
    case CART_READER_TAP_PREV:     cart_reader_ui_turn(r, -1); break;
    case CART_READER_TAP_NEXT:     cart_reader_ui_turn(r, 1); break;
    case CART_READER_TAP_MENU:     return CART_READER_MARKS_MIDDLE;
    case CART_READER_TAP_BACK:     return CART_READER_MARKS_BACK;
    case CART_READER_TAP_CONTENTS: (void)cart_reader_menu_contents(menu, ui, r, screen); break;
    case CART_READER_TAP_MARKS:    show_marks(m, r); break;
    case CART_READER_TAP_BOOKMARK:
        m->marked = (r->at.flags & CART_READER_PAGE_BOOKMARK) != 0u;
        switch_bookmark(m, r);
        break;
    case CART_READER_TAP_CLEAN:    m->err = cart_ui_commit(ui, CART_REFRESH_QUALITY); break;
    default: break;
    }
    return CART_READER_MARKS_DONE;
}

static cart_reader_marks_result_t looked(cart_reader_marks_t *m, cart_ui_t *ui, cart_reader_ui_t *r,
                                         cart_reader_menu_t *menu, uint32_t screen, const cart_event_t *ev)
{
    cart_reader_selection_t s;
    if (ev->arg1 != CART_OK || !cart_reader_selection_decode(ev->payload, ev->payload_len, &s) || s.length == 0u) {
        return do_action(m, ui, r, menu, screen, cart_reader_menu_tap(r, m->x0, m->y0));
    }
    m->top = s.top;
    m->bottom = s.bottom;
    if ((s.flags & CART_READER_SELECTION_OTHERS) != 0u) {
        m->others = s.mark;
        return CART_READER_MARKS_OTHERS;
    }
    if (s.mark == 0u) { /* a word with its meaning above */
        m->from = s.at;
        m->length = s.length;
        start_lookup(m, r, CART_READER_KEEP);
        return CART_READER_MARKS_DONE;
    }
    m->mark = s.mark;
    m->style = s.style;
    m->bare = false;
    (void)start_pair(m, r, NOTE, CART_READER_OP_GET_NOTE, s.mark);
    return CART_READER_MARKS_DONE;
}

static void selected(cart_reader_marks_t *m, cart_reader_ui_t *r, const cart_event_t *ev)
{
    cart_reader_selection_t s;
    if (m->mode != HOLDING && m->mode != SELECTED) return;
    if (ev->arg1 != CART_OK || !cart_reader_selection_decode(ev->payload, ev->payload_len, &s)) return;
    const bool other = s.length != m->length || s.top != m->top || s.bottom != m->bottom;
    m->from = s.at;
    m->length = s.length;
    m->word = (s.flags & CART_READER_SELECTION_WORD) != 0u;
    m->top = s.top;
    m->bottom = s.bottom;
    if (other) refresh(m, r);
}

static void read_note(cart_reader_marks_t *m, const cart_event_t *ev)
{
    size_t len = CART_READER_NOTE_MAX;
    uint32_t total = 0u;
    m->too_long = false;
    m->text[0] = '\0';
    if (ev->arg1 != CART_OK || ev->handle == CART_HANDLE_INVALID) return;
    if (cart_blob_read(ev->handle, 0u, (uint8_t *)m->text, &len, &total) != CART_OK) return;
    m->too_long = total > len;
    while (m->too_long && len != 0u && !cart_utf8_valid((const uint8_t *)m->text, len)) --len;
    m->text[len] = '\0';
}

static cart_err_t show_row(cart_reader_marks_t *m, cart_ui_t *ui, cart_handle_t blob, uint32_t i)
{
    uint8_t *raw = (uint8_t *)m->text;
    (void)sizeof(char[sizeof(m->text) >= CART_READER_MARK_SIZE ? 1 : -1]);
    size_t len = CART_READER_MARK_SIZE;
    const cart_err_t err = cart_blob_read(blob, i * CART_READER_MARK_SIZE, raw, &len, NULL);
    if (err != CART_OK) return err;
    cart_rd_t rd = cart_rd_init(raw, len);
    cart_reader_mark_t e;
    if (!cart_reader_mark_decode(&rd, &e)) return CART_ERR_FAULT;
    const bool bookmark = (e.flags & CART_READER_MARK_BOOKMARK) != 0u;
    cart_ui_set(ui, m->row[i], CART_UI_PROP_ITEM_INDEX, m->asked + i);
    cart_ui_text(ui, m->row[i], CART_UI_PROP_TEXT, e.text[0] != '\0' ? e.text : "书签");
    cart_ui_text(ui, m->row[i], CART_UI_PROP_DETAIL,
                 (e.flags & CART_READER_MARK_LOST) != 0u ? "原文改过，找不到这里了" : bookmark ? "书签"
                 : e.note[0] != '\0' ? e.note : styles[e.style]);
    m->at[i] = e.at;
    m->id[i] = e.mark;
    m->flags[i] = e.flags;
    m->look[i] = (uint8_t)e.style;
    return CART_OK;
}

static void show_rows(cart_reader_marks_t *m, cart_ui_t *ui, const cart_event_t *ev)
{
    cart_reader_marks_head_t h;
    if (m->mode != LISTING || m->list == 0u || m->want_count != 0u) return;
    m->err = (cart_err_t)ev->arg1;
    if (m->err == CART_OK && !cart_reader_marks_head_decode(ev->payload, ev->payload_len, &h)) m->err = CART_ERR_FAULT;
    for (uint32_t i = 0u; i < CART_READER_MARKS_ROWS && m->err == CART_OK; ++i) {
        m->id[i] = 0u;
        if (i < h.count) m->err = show_row(m, ui, ev->handle, i);
        else cart_ui_set(ui, m->row[i], CART_UI_PROP_ITEM_INDEX, UINT32_MAX);
    }
    commit(m, ui);
}

static void saved(cart_reader_marks_t *m, cart_ui_t *ui, cart_reader_ui_t *r, uint8_t what, cart_err_t err)
{
    if (err != CART_OK) {
        m->err = err;
        if (m->sheet == 0u) return;
        cart_ui_text(ui, m->sheet, CART_UI_PROP_TEXT, "没有保存，请检查存储卡");
        commit(m, ui);
        return;
    }
    const bool stay = what == BOOKMARK || (what == MARK && m->mode == CHANGING);
    m->mode = m->mode == IDLE ? IDLE : CHANGING; /* nothing is selected any more */
    if (!stay) put_away(m, ui);
    refresh(m, r);
}

static cart_reader_marks_result_t answered(cart_reader_marks_t *m, cart_ui_t *ui, cart_reader_ui_t *r,
                                           cart_reader_menu_t *menu, uint32_t screen, const cart_event_t *ev)
{
    const uint8_t what = m->what;
    cart_reader_marks_result_t result = CART_READER_MARKS_DONE;
    cart_reader_marks_head_t h;
    cart_reader_word_t word;
    m->request = 0u;
    m->what = NOTHING;
    switch (what) {
    case LOOK:   result = looked(m, ui, r, menu, screen, ev); break;
    case SELECT: selected(m, r, ev); break;
    case CLEAR:  refresh(m, r); break;
    case NOTE:
        read_note(m, ev);
        offer_changes(m, ui, r, screen);
        break;
    case LOOKUP:
        if (m->mode != IDLE && m->mode != SELECTED && m->mode != WORD) break;
        if (ev->arg1 != CART_OK || !cart_reader_word_decode(ev->payload, ev->payload_len, &word)) word = (cart_reader_word_t){0};
        open_word(m, ui, r, screen, ev, &word);
        break;
    case LEARN:
        m->err = (cart_err_t)ev->arg1;
        if (!m->clear) refresh(m, r); /* or else after that */
        break;
    case MARK:
    case UNMARK:
    case BOOKMARK: saved(m, ui, r, what, (cart_err_t)ev->arg1); break;
    case COUNT:
        m->total = ev->arg1 == CART_OK && cart_reader_marks_head_decode(ev->payload, ev->payload_len, &h) ? h.total : 0u;
        open_list(m, ui, screen);
        break;
    case ROWS:   show_rows(m, ui, ev); break;
    default:     break;
    }
    if (ev->handle != CART_HANDLE_INVALID) (void)cart_handle_drop(ev->handle);
    return result;
}

/* Starts what waits, one after the other. */
static void proceed(cart_reader_marks_t *m, cart_ui_t *ui, const cart_reader_ui_t *r, uint32_t screen)
{
    if (m->request != 0u || r->doc == CART_HANDLE_INVALID) return;
    if (m->learn.length != 0u) {
        const cart_reader_lookup_t q = m->learn;
        m->learn.length = 0u;
        (void)start_word(m, r, LEARN, CART_READER_OP_MARK_WORD, &q);
    } else if (m->clear) {
        m->clear = false;
        (void)start_select(m, r, CLEAR, CART_READER_SELECT_CLEAR, 0, 0);
    } else if (m->grab) {
        m->grab = false;
        (void)start_select(m, r, SELECT, m->mode == HOLDING ? CART_READER_SELECT_WORD : CART_READER_SELECT_GRAB, m->x0,
                           m->y0);
    } else if (m->extend) {
        m->extend = false;
        (void)start_select(m, r, SELECT, CART_READER_SELECT_EXTEND, m->x, m->y);
    } else if (m->lifted) {
        m->lifted = false;
        if (m->length != 0u) offer_styles(m, ui, r, screen);
        else m->mode = IDLE; /* no word there */
    } else if (m->list != 0u && m->want_count != 0u) {
        m->want_count = 0u;
        ask_rows(m, r, ROWS);
    }
}

/* ---- The person ---- */

static cart_reader_marks_result_t touched(cart_reader_marks_t *m, cart_ui_t *ui, cart_reader_ui_t *r,
                                          cart_reader_menu_t *menu, uint32_t screen, const cart_ui_event_t *e)
{
    const bool down = e->value == CART_UI_TOUCH_DOWN || e->value == CART_UI_TOUCH_HOLD || e->value == CART_UI_TOUCH_TAP;
    m->x = e->x;
    m->y = e->y;
    if (down) {
        m->x0 = e->x;
        m->y0 = e->y;
        m->moved = false;
    }
    if (r->status != CART_READER_UI_READY) return CART_READER_MARKS_DONE;
    switch (e->value) {
    case CART_UI_TOUCH_TAP:
        if (m->mode != IDLE) { /* beside the panel */
            put_away(m, ui);
            return CART_READER_MARKS_DONE;
        }
        if ((r->at.flags & (CART_READER_PAGE_MARKS | CART_READER_PAGE_GLOSSES)) != 0u && m->request == 0u &&
            start_select(m, r, LOOK, CART_READER_SELECT_LOOK, m->x, m->y) == CART_OK) {
            return CART_READER_MARKS_DONE;
        }
        return do_action(m, ui, r, menu, screen, cart_reader_menu_tap(r, m->x0, m->y0));
    case CART_UI_TOUCH_HOLD:
        put_away(m, ui);
        m->mode = HOLDING;
        m->grab = true;
        break;
    case CART_UI_TOUCH_MOVE:
        if (m->mode == SELECTED && !m->moved) m->grab = true;
        m->moved = true;
        m->extend = m->mode == HOLDING || m->mode == SELECTED;
        break;
    case CART_UI_TOUCH_UP:
        if (m->mode == SELECTED && !m->moved) {
            put_away(m, ui);
        } else if (m->mode == HOLDING || m->mode == SELECTED) {
            m->extend = m->moved;
            m->lifted = true;
        }
        break;
    default: break;
    }
    return CART_READER_MARKS_DONE;
}

static void save_note(cart_reader_marks_t *m, cart_ui_t *ui, const cart_reader_ui_t *r)
{
    if (m->request != 0u) return;
    m->err = cart_ui_get_text(ui, m->input, m->text, sizeof(m->text));
    if (m->err != CART_OK) return;
    (void)start_mark(m, ui, r, m->mark != 0u ? CART_READER_KEEP : CART_READER_LINE, true);
}

static void pick_row(cart_reader_marks_t *m, cart_ui_t *ui, cart_reader_ui_t *r, uint32_t i)
{
    if (m->id[i] == 0u || m->request != 0u) return;
    if ((m->flags[i] & CART_READER_MARK_LOST) == 0u) {
        const cart_reader_loc_t where = m->at[i];
        put_away(m, ui);
        m->err = cart_reader_ui_go_to(r, where);
        return;
    }
    m->mark = m->id[i];
    m->style = m->look[i];
    m->bare = (m->flags[i] & CART_READER_MARK_BOOKMARK) != 0u;
    m->top = m->bottom = 0u;
    (void)start_pair(m, r, NOTE, CART_READER_OP_GET_NOTE, m->mark);
}

static bool pressed(cart_reader_marks_t *m, cart_ui_t *ui, cart_reader_ui_t *r, cart_reader_menu_t *menu, uint32_t screen,
                    const cart_ui_event_t *e)
{
    const bool click = e->kind == CART_UI_EV_CLICK;
    if (e->node_id == m->open_list && click) {
        cart_reader_menu_hide(menu, ui);
        show_marks(m, r);
        return true;
    }
    if (e->node_id == m->bookmark && click) {
        cart_reader_menu_hide(menu, ui); /* what it did is on the page */
        switch_bookmark(m, r);
        return true;
    }
    if (m->sheet == 0u) return false;
    if (e->node_id == m->sheet) { /* a note is not thrown away by a slip of the finger */
        if (e->kind == CART_UI_EV_SHEET_DISMISSED && m->mode != WRITING) put_away(m, ui);
        return true;
    }
    for (uint32_t i = 0u; i < 4u; ++i) {
        if (e->node_id != m->button[i]) continue;
        if (click) (void)start_mark(m, ui, r, (uint16_t)i, false);
        return true;
    }
    if (e->node_id == m->pills) {
        if (e->kind == CART_UI_EV_PILL_SELECTED && e->value < 4) (void)start_mark(m, ui, r, (uint16_t)e->value, false);
        return true;
    }
    if (e->node_id == m->list) {
        if (e->kind == CART_UI_EV_LIST_REQUEST_RANGE) {
            m->want = e->start;
            m->want_count = e->count;
        }
        return true;
    }
    for (uint32_t i = 0u; m->list != 0u && i < CART_READER_MARKS_ROWS; ++i) {
        if (e->node_id != m->row[i]) continue;
        if (click) pick_row(m, ui, r, i);
        return true;
    }
    if (choose_entry(m, r, e)) return true;
    if (!click) return false;
    if (e->node_id == m->write) open_note(m, ui, screen);
    else if (e->node_id == m->remove && m->request == 0u) (void)start_pair(m, r, UNMARK, CART_READER_OP_UNMARK, m->mark);
    else if (e->node_id == m->look_up && m->request == 0u) start_lookup(m, r, CART_READER_KEEP);
    else if (e->node_id == m->unknown) toggle_unknown(m, ui);
    else if (e->node_id == m->know) {
        m->state = CART_READER_WORD_KNOWN;
        put_away(m, ui);
    }
    else if (e->node_id == m->save) save_note(m, ui, r);
    else if (e->node_id == m->cancel) put_away(m, ui);
    else return false;
    return true;
}

void cart_reader_marks_attach(cart_reader_marks_t *m, cart_ui_t *ui, uint32_t canvas)
{
    if (!m || !ui) return;
    *m = (cart_reader_marks_t){.canvas = canvas, .request = m->request}; /* its answer is for nobody */
    cart_ui_metrics_t metrics;
    m->touch = cart_ui_metrics(ui, &metrics) == CART_OK && (metrics.caps & (uint32_t)CART_UI_CAP_TOUCH) != 0u;
    follow_finger(m, ui, false);
}

void cart_reader_marks_detach(cart_reader_marks_t *m, cart_ui_t *ui)
{
    if (!m || !ui || m->canvas == 0u) return;
    put_away(m, ui);
    if (m->learn.length != 0u && m->request == 0u) {
        const cart_reader_ui_t r = {.svc_id = m->svc_id};
        (void)start_word(m, &r, NOTHING, CART_READER_OP_MARK_WORD, &m->learn);
    }
    *m = (cart_reader_marks_t){.request = m->request};
}

void cart_reader_marks_menu(cart_reader_marks_t *m, cart_ui_t *ui, const cart_reader_ui_t *r,
                            const cart_reader_menu_t *menu)
{
    if (!m || !ui || !r || !menu || menu->sheet == 0u) return;
    m->open_list = button(ui, menu->actions, "笔记");
    /* A button, since a row of its own makes the menu higher than the screen. */
    m->marked = (r->at.flags & CART_READER_PAGE_BOOKMARK) != 0u;
    m->bookmark = button(ui, menu->actions, m->marked ? "去书签" : "加书签");
}

cart_reader_marks_result_t cart_reader_marks_event(cart_reader_marks_t *m, cart_ui_t *ui, cart_reader_ui_t *r,
                                                   cart_reader_menu_t *menu, uint32_t screen, const cart_event_t *ev)
{
    if (!m || !ui || !r || !menu || !ev) return CART_READER_MARKS_NONE;
    cart_reader_marks_result_t result = CART_READER_MARKS_NONE;
    cart_ui_event_t e;
    if (ev->type == CART_EV_ASYNC_DONE) {
        if (m->request == 0u || ev->arg0 != m->request) return CART_READER_MARKS_NONE;
        result = answered(m, ui, r, menu, screen, ev);
    } else if (m->canvas == 0u) {
        return CART_READER_MARKS_NONE;
    } else if (ev->type == CART_EV_KEY && (ev->arg0 == CART_KEY_BACK || ev->arg0 == CART_KEY_MENU) && m->mode != IDLE) {
        put_away(m, ui);
        result = CART_READER_MARKS_DONE;
    } else if (ev->type == CART_EV_KEY && ev->arg0 >= CART_READER_TAP_CONTENTS && ev->arg0 <= CART_READER_TAP_CLEAN) {
        result = CART_READER_MARKS_DONE;
        if (m->mode == IDLE && menu->sheet == 0u && r->status == CART_READER_UI_READY) {
            result = do_action(m, ui, r, menu, screen, ev->arg0);
        }
    } else if (cart_ui_event_decode(ev, ui->svc_id, &e)) {
        if (e.node_id == m->canvas && e.kind == CART_UI_EV_TOUCH) {
            result = touched(m, ui, r, menu, screen, &e);
        } else if ((e.node_id == m->canvas && e.kind == CART_UI_EV_SWIPE_PAGE) || e.kind == CART_UI_EV_RESIZED) {
            if (m->mode != WRITING && m->mode != LISTING) put_away(m, ui); /* and the page turns */
        } else if (pressed(m, ui, r, menu, screen, &e)) {
            result = CART_READER_MARKS_DONE;
        }
    }
    proceed(m, ui, r, screen);
    return result;
}
