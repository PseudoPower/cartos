/* The shelf of a WeRead account and its books, which come chapter by chapter as
 * they are read, or all at once. What other readers underlined is dotted; a tap on
 * it shows what they wrote. */
#include "cart_reader_marks.h"
#include "cart_text.h"
#include "cart_weread_v1.h"

#define ROWS     8u
#define NONE     UINT32_MAX
#define DEEP     48u   /* pages of thoughts to go back to */
#define SHOWN    6u    /* thoughts on one page, at most */
#define PIECE    1020u /* of a text in one node */
#define PREFIX   "weread:"

enum { NOWHERE = 0, LOGIN = 1, SHELF = 2, BOOK = 3 };

/* Where a page of thoughts begins, or of the replies to one. */
typedef struct {
    uint32_t thought; /* NONE: the thoughts */
    uint32_t from;    /* the first in the blob */
    uint16_t item;    /* in it */
    uint16_t offset;  /* in its text */
} place_t;

typedef struct {
    uint32_t           mark;
    uint32_t           sheet, column, next, prev, close;
    uint32_t           reply[SHOWN]; /* buttons, and whose replies */
    uint32_t           whose[SHOWN];
    uint32_t           request;
    cart_handle_t      blob;
    place_t            have;         /* thought and from of the blob */
    cart_weread_page_t page;
    place_t            at, after;    /* after.item NONE16: no more */
    place_t            back[DEEP];
    uint32_t           deep;
} talk_t;
#define NONE16 UINT16_MAX

typedef struct {
    uint16_t            weread, reader;
    uint8_t             where;
    uint32_t            screen, page; /* page: what is on it but the canvas */
    cart_weread_state_t now;
    bool                fresh;        /* the shelf has been asked for since the start */
    cart_err_t          err;          /* of that */
    /* Login. */
    uint32_t            image, line, again, back;
    uint32_t            logging;      /* requests in flight, 0 = none */
    /* Shelf. */
    uint32_t            title, list, more, row[ROWS], first, filled;
    char                id[ROWS][CART_WEREAD_ID_MAX + 1u];
    bool                can[ROWS];
    uint32_t            refreshing, opening, leaving;
    bool                contents; /* opening takes longer, and the card says so */
    uint32_t            sheet, update, log_out, log_in, hide;
    /* A card over everything. */
    uint32_t            card, card_go, card_leave;
    /* Book. */
    uint32_t            canvas;
    uint32_t            shelf, load, others; /* in the menu, the last two with its more settings */
    bool                bar, waiting, missing;
    uint32_t            fetching, fetched; /* request, and its chapter */
    uint32_t            marked;            /* chapter + 1 to be drawn again once it is there */
    uint32_t            ahead;             /* this chapter has been asked for in advance */
    cart_ui_t           ui;
    cart_reader_ui_t    view;
    cart_reader_menu_t  menu;
    cart_reader_marks_t marks;
    talk_t              talk;
    char                book[sizeof(PREFIX) + CART_WEREAD_ID_MAX];
    char                text[PIECE + 4u];
    uint8_t             io[CART_WEREAD_HEAD_SIZE + CART_WEREAD_ITEM_MAX];
    uint8_t             batch[CART_UI_BATCH_MAX];
} state_t;

static cart_err_t commit(state_t *s) { return cart_ui_commit(&s->ui, CART_REFRESH_AUTO); }

static uint32_t add(state_t *s, uint32_t parent, cart_ui_kind_t kind, const char *text)
{
    const uint32_t id = cart_ui_add(&s->ui, kind, parent);
    if (text) cart_ui_text(&s->ui, id, CART_UI_PROP_TEXT, text);
    return id;
}

/* A button, or a tap beside the sheet. */
static bool pressed(const cart_ui_event_t *e, uint32_t sheet)
{
    return e->kind == CART_UI_EV_CLICK || (e->kind == CART_UI_EV_SHEET_DISMISSED && e->node_id == sheet);
}

static uint32_t ask(const state_t *s, uint16_t op, const uint32_t *v, size_t n)
{
    uint8_t req[12] = {0};
    uint32_t id = 0u;
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    for (size_t i = 0u; i < n; ++i) cart_wr_u32(&w, v[i]);
    return cart_svc_start(s->weread, op, req, w.len, &id) == CART_OK ? id : 0u;
}

static cart_err_t tell(const state_t *s, uint16_t op, uint32_t v)
{
    uint8_t req[4];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, v);
    return cart_svc_call(s->weread, op, req, w.len, NULL, NULL);
}

static void look(state_t *s)
{
    uint8_t resp[CART_WEREAD_STATE_SIZE];
    size_t len = sizeof(resp);
    if (cart_svc_call(s->weread, CART_WEREAD_OP_GET_STATE, NULL, 0u, resp, &len) != CART_OK ||
        !cart_weread_state_decode(resp, len, &s->now)) {
        s->now = (cart_weread_state_t){.login = CART_WEREAD_FAILED};
    }
}

static const char *explain(cart_err_t err)
{
    switch (err) {
    case CART_ERR_IO:        return "没有连上网络";
    case CART_ERR_DENIED:    return "登录已经失效，请重新登录";
    case CART_ERR_QUOTA:     return "这一章还没有购买";
    case CART_ERR_NOT_FOUND: return "找不到，可能已经下架";
    case CART_ERR_VERSION:   return "这种格式的书打不开";
    case CART_ERR_NOMEM:     return "内存不足";
    default:                 return "微信读书的回答看不懂";
    }
}

/* ---- The card ---- */

static void remove_card(state_t *s)
{
    if (s->card != 0u) cart_ui_remove(&s->ui, s->card);
    s->card = s->card_go = s->card_leave = 0u;
}

static cart_err_t show_card(state_t *s, const char *title, const char *text, const char *go, const char *leave)
{
    remove_card(s);
    s->card = add(s, s->screen, CART_UI_MODAL_CARD, title);
    (void)add(s, s->card, CART_UI_TEXT, text);
    if (go) s->card_go = add(s, s->card, CART_UI_ROW_BTN, go);
    if (leave) s->card_leave = add(s, s->card, CART_UI_ROW_BTN, leave);
    return commit(s);
}

/* ---- Login ---- */

static uint32_t new_page(state_t *s, uint8_t where)
{
    if (s->page != 0u) cart_ui_remove(&s->ui, s->page);
    remove_card(s);
    s->title = s->list = s->more = s->image = s->line = s->again = s->back = 0u;
    s->where = where;
    s->page = add(s, s->screen, CART_UI_COLUMN, NULL);
    cart_ui_set(&s->ui, s->page, CART_UI_PROP_WEIGHT, 1u);
    return s->page;
}

static const char *login_line(const state_t *s)
{
    if (s->logging != 0u) return "正在取二维码…";
    switch (s->now.login) {
    case CART_WEREAD_STARTING: return "正在准备…";
    case CART_WEREAD_CODE:     return "请用微信扫描二维码";
    case CART_WEREAD_SCANNED:  return "已经扫描，请在手机上确认";
    case CART_WEREAD_TOO_LATE: return "二维码过期了";
    case CART_WEREAD_REFUSED:  return "手机上取消了登录";
    case CART_WEREAD_FAILED:   return "没有成功，请检查网络";
    default:                   return "登录以后可以看书架上的书。\n只读取，不会改动账号里的任何内容。";
    }
}

static bool has_code(const state_t *s)
{
    return s->logging == 0u && (s->now.login == CART_WEREAD_CODE || s->now.login == CART_WEREAD_SCANNED);
}

static cart_err_t show_login(state_t *s, cart_handle_t code)
{
    const uint32_t page = new_page(s, LOGIN);
    s->title = add(s, page, CART_UI_TOP_BAR, "微信读书");
    const uint32_t body = add(s, page, CART_UI_COLUMN, NULL);
    cart_ui_set(&s->ui, body, CART_UI_PROP_WEIGHT, 1u);
    cart_ui_set(&s->ui, body, CART_UI_PROP_PADDING, 24u);
    cart_ui_set(&s->ui, body, CART_UI_PROP_GAP, 24u);
    cart_ui_set(&s->ui, body, CART_UI_PROP_ALIGN, 1u);
    if (code != CART_HANDLE_INVALID) {
        s->image = add(s, body, CART_UI_IMAGE, NULL);
        cart_ui_set(&s->ui, s->image, CART_UI_PROP_SURFACE, code);
    }
    s->line = add(s, body, CART_UI_TEXT, login_line(s));
    if (s->logging == 0u && s->now.login != CART_WEREAD_STARTING && !has_code(s)) {
        s->again = add(s, body, CART_UI_ROW_BTN, s->now.login == CART_WEREAD_OUT ? "用微信登录" : "再来一次");
    }
    if (s->now.name[0] != '\0') s->back = add(s, body, CART_UI_ROW_BTN, "返回书架");
    return commit(s);
}

static cart_err_t follow_login(state_t *s)
{
    if (has_code(s) && s->image != 0u) {
        cart_ui_text(&s->ui, s->line, CART_UI_PROP_TEXT, login_line(s));
        return commit(s);
    }
    return show_login(s, CART_HANDLE_INVALID);
}

static cart_err_t log_in(state_t *s)
{
    s->logging = ask(s, CART_WEREAD_OP_LOGIN, NULL, 0u);
    if (s->logging == 0u) s->now.login = CART_WEREAD_FAILED;
    return show_login(s, CART_HANDLE_INVALID);
}

/* ---- Shelf ---- */

static const char *shelf_title(state_t *s)
{
    cart_text_t t = cart_text(s->text, sizeof(s->text));
    cart_text_add(&t, "书架");
    if (s->refreshing != 0u && s->now.books == 0u) {
        cart_text_add(&t, " · 正在更新");
    } else if (s->err != CART_OK) {
        cart_text_add(&t, " · ");
        cart_text_add(&t, explain(s->err));
    } else {
        cart_text_add(&t, " · ");
        cart_text_u32(&t, s->now.books);
        cart_text_add(&t, " 本");
    }
    return s->text;
}

static cart_err_t show_shelf(state_t *s)
{
    const uint32_t page = new_page(s, SHELF);
    s->title = add(s, page, CART_UI_TOP_BAR, shelf_title(s));
    s->more = add(s, s->title, CART_UI_ROW_BTN, "更多");
    if (s->now.books == 0u) {
        (void)add(s, page, CART_UI_TEXT, s->refreshing != 0u ? "正在读取书架…" : "书架上还没有书");
        return commit(s);
    }
    s->list = add(s, page, CART_UI_LIST_VIEW, NULL);
    cart_ui_set(&s->ui, s->list, CART_UI_PROP_ITEM_COUNT, s->now.books);
    cart_ui_set(&s->ui, s->list, CART_UI_PROP_PAGE_SIZE, ROWS);
    if (s->first != 0u && s->first < s->now.books) cart_ui_set(&s->ui, s->list, CART_UI_PROP_ITEM_INDEX, s->first);
    for (uint32_t i = 0u; i < ROWS; ++i) {
        s->row[i] = i < s->now.books ? add(s, s->list, CART_UI_ROW_BTN, NULL) : 0u;
        s->id[i][0] = '\0';
        if (s->row[i] != 0u) cart_ui_set(&s->ui, s->row[i], CART_UI_PROP_ITEM_INDEX, NONE);
    }
    return commit(s);
}

static void refresh(state_t *s)
{
    if (s->refreshing != 0u) return;
    s->err = CART_OK;
    s->refreshing = ask(s, CART_WEREAD_OP_REFRESH, NULL, 0u);
}

static bool fill_row(state_t *s, uint32_t i, uint32_t index)
{
    uint8_t req[CART_WEREAD_LIST_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_weread_list_encode(&w, index, 1u);
    size_t len = sizeof(s->io);
    if (cart_svc_call(s->weread, CART_WEREAD_OP_LIST, req, w.len, s->io, &len) != CART_OK) return false;
    cart_rd_t r = cart_rd_init(s->io, len);
    uint16_t count;
    cart_weread_item_t e;
    if (!cart_weread_head_decode(&r, &count) || count != 1u || !cart_weread_item_decode(&r, &e)) return false;
    memcpy(s->id[i], e.id, e.id_len);
    s->id[i][e.id_len] = '\0';
    s->can[i] = (e.flags & CART_WEREAD_BOOK_READABLE) != 0u;
    cart_ui_put_text(&s->ui.w, s->row[i], CART_UI_PROP_TEXT, e.title, e.title_len);
    cart_text_t t = cart_text(s->text, sizeof(s->text));
    if (!s->can[i]) {
        cart_text_add(&t, "打不开这种书");
    } else {
        memcpy(s->text, e.author, e.author_len);
        s->text[e.author_len] = '\0';
        t.len = e.author_len;
        if (e.percent != 0u) {
            cart_text_add(&t, e.author_len != 0u ? " · " : "");
            cart_text_u32(&t, e.percent);
            cart_text_add(&t, "%");
        }
    }
    cart_ui_text(&s->ui, s->row[i], CART_UI_PROP_DETAIL, s->text);
    return true;
}

static cart_err_t fill(state_t *s, uint32_t first, uint32_t count)
{
    s->first = first;
    s->filled = count;
    for (uint32_t i = 0u; i < ROWS; ++i) {
        if (s->row[i] == 0u) break;
        s->id[i][0] = '\0';
        const bool there = i < count && fill_row(s, i, first + i);
        cart_ui_set(&s->ui, s->row[i], CART_UI_PROP_ITEM_INDEX, there ? first + i : NONE);
        const cart_err_t err = commit(s); /* long titles: each in a batch */
        if (err != CART_OK) return err;
    }
    return CART_OK;
}

/* What has changed on the shelf, where it is. */
static cart_err_t renew_shelf(state_t *s, uint32_t books)
{
    if (s->list == 0u || books != s->now.books) return show_shelf(s);
    cart_ui_text(&s->ui, s->title, CART_UI_PROP_TEXT, shelf_title(s));
    const cart_err_t err = commit(s);
    return err == CART_OK ? fill(s, s->first, s->filled) : err;
}

static void close_sheet(state_t *s)
{
    if (s->sheet != 0u) cart_ui_remove(&s->ui, s->sheet);
    s->sheet = s->update = s->log_out = s->log_in = s->hide = 0u;
}

static cart_err_t show_account(state_t *s)
{
    close_sheet(s);
    s->sheet = add(s, s->screen, CART_UI_BOTTOM_SHEET, s->now.name[0] != '\0' ? s->now.name : "账号");
    (void)add(s, s->sheet, CART_UI_TEXT, (s->now.flags & CART_WEREAD_EXPIRED) != 0u ? "登录已经失效，下载过的章节还能看。"
                                                                                  : "已经登录。退出以后，下载过的章节会留在存储卡上。");
    uint32_t row = add(s, s->sheet, CART_UI_ROW, NULL);
    s->log_in = add(s, row, CART_UI_ROW_BTN, "重新登录");
    s->log_out = add(s, row, CART_UI_ROW_BTN, "退出登录");
    row = add(s, s->sheet, CART_UI_ROW, NULL);
    s->update = add(s, row, CART_UI_ROW_BTN, "更新书架");
    s->hide = add(s, row, CART_UI_ROW_BTN, "关闭");
    return commit(s);
}

static cart_err_t open_selected(state_t *s, uint32_t i)
{
    if (s->opening != 0u || s->id[i][0] == '\0') return CART_OK;
    if (!s->can[i]) return show_card(s, "无法打开", explain(CART_ERR_VERSION), NULL, "返回");
    memcpy(s->book, PREFIX, sizeof(PREFIX) - 1u);
    memcpy(s->book + sizeof(PREFIX) - 1u, s->id[i], sizeof(s->id[i]));
    const size_t n = strlen(s->id[i]);
    s->contents = false;
    if (cart_svc_start(s->weread, CART_WEREAD_OP_OPEN, (const uint8_t *)s->id[i], n, &s->opening) != CART_OK) s->opening = 0u;
    return show_card(s, "正在打开", "马上就好", NULL, NULL);
}

/* ---- What others say ---- */

static void drop_blob(talk_t *t)
{
    if (t->blob != CART_HANDLE_INVALID) (void)cart_handle_drop(t->blob);
    t->blob = CART_HANDLE_INVALID;
}

static void close_talk(state_t *s)
{
    talk_t *t = &s->talk;
    if (t->sheet != 0u) cart_ui_remove(&s->ui, t->sheet);
    drop_blob(t);
    *t = (talk_t){.request = t->request};
}

static uint32_t talk_sheet(state_t *s, const char *title)
{
    talk_t *t = &s->talk;
    if (t->sheet != 0u) cart_ui_remove(&s->ui, t->sheet);
    t->next = t->prev = t->close = 0u;
    memset(t->reply, 0, sizeof(t->reply));
    t->sheet = add(s, s->screen, CART_UI_BOTTOM_SHEET, title);
    return t->sheet;
}

static cart_err_t talk_line(state_t *s, const char *line)
{
    (void)add(s, talk_sheet(s, "大家的想法"), CART_UI_TEXT, line);
    s->talk.close = add(s, add(s, s->talk.sheet, CART_UI_ROW, NULL), CART_UI_ROW_BTN, "关闭");
    return commit(s);
}

static void add_date(cart_text_t *t, uint32_t unix_s)
{
    /* Days since 1 March of year 0, in China. */
    const uint32_t z = (unix_s + 28800u) / 86400u + 719468u, era = z / 146097u, doe = z - era * 146097u;
    const uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    const uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u), mp = (5u * doy + 2u) / 153u;
    const uint32_t month = mp < 10u ? mp + 3u : mp - 9u;
    cart_text_add(t, " · ");
    cart_text_u32(t, yoe + era * 400u + (month <= 2u ? 1u : 0u));
    cart_text_add(t, "-");
    cart_text_u32(t, month);
    cart_text_add(t, "-");
    cart_text_u32(t, doy - (153u * mp + 2u) / 5u + 1u);
}

static bool read_blob(const state_t *s, uint32_t at, void *to, size_t n)
{
    size_t len = n;
    return cart_blob_read(s->talk.blob, at, (uint8_t *)to, &len, NULL) == CART_OK && len == n;
}

/* The k-th of the blob; *at: where its texts begin. */
static bool find_item(const state_t *s, uint32_t k, cart_weread_thought_t *out, uint32_t *at)
{
    uint8_t head[CART_WEREAD_THOUGHT_HEAD];
    *at = 0u;
    for (uint32_t i = 0u;; ++i) {
        if (!read_blob(s, *at, head, sizeof(head)) || !cart_weread_thought_decode(head, sizeof(head), out)) return false;
        *at += (uint32_t)sizeof(head);
        if (i == k) return true;
        *at += (uint32_t)out->author_len + out->to_len + out->text_len;
    }
}

static bool add_name(state_t *s, cart_text_t *t, uint32_t at, uint32_t n)
{
    if (t->len + n + 1u > sizeof(s->text) || !read_blob(s, at, s->text + t->len, n)) return false;
    t->len += n;
    s->text[t->len] = '\0';
    return true;
}

static uint16_t height_of(const state_t *s, uint32_t node)
{
    uint16_t w = 0u, h = 0u;
    return cart_ui_size(&s->ui, node, &w, &h) == CART_OK ? h : 0u;
}

typedef struct {
    uint32_t who, words, button;
    uint32_t left;  /* bytes of the text from here */
    uint32_t shown; /* of these */
    uint32_t replies;
} piece_t;

/* One thought from offset on, at the end of the column. */
static bool put_piece(state_t *s, uint32_t k, uint32_t offset, piece_t *p)
{
    cart_weread_thought_t h;
    uint32_t at;
    *p = (piece_t){0};
    if (!find_item(s, k, &h, &at) || offset > h.text_len) return false;
    cart_text_t t = cart_text(s->text, sizeof(s->text));
    if (!add_name(s, &t, at, h.author_len)) return false;
    if (h.author_len == 0u) cart_text_add(&t, "匿名");
    if (h.to_len != 0u) {
        cart_text_add(&t, " 回复 ");
        if (!add_name(s, &t, at + h.author_len, h.to_len)) return false;
    }
    if (h.likes != 0u) {
        cart_text_add(&t, " · ");
        cart_text_u32(&t, h.likes);
        cart_text_add(&t, " 赞");
    }
    if (h.created != 0u) add_date(&t, h.created);
    if (offset != 0u) cart_text_add(&t, "（接上页）");
    p->who = add(s, s->talk.column, CART_UI_TEXT, s->text);
    cart_ui_set(&s->ui, p->who, CART_UI_PROP_FONT_PX, s->menu.style.font_px * 4u / 5u);
    p->left = h.text_len - offset;
    p->shown = p->left < PIECE ? p->left : PIECE;
    if (!read_blob(s, at + h.author_len + h.to_len + offset, s->text, p->shown)) return false;
    while (p->shown < p->left && p->shown != 0u && !cart_utf8_valid((const uint8_t *)s->text, p->shown)) --p->shown;
    s->text[p->shown] = '\0';
    p->words = add(s, s->talk.column, CART_UI_TEXT, s->text);
    cart_ui_set(&s->ui, p->words, CART_UI_PROP_FONT_PX, s->menu.style.font_px);
    p->replies = h.replies;
    return commit(s) == CART_OK;
}

/* So that it is not higher than that, with what is before it. */
static bool shorten(state_t *s, piece_t *p, uint32_t limit)
{
    uint32_t low = 0u, high = p->shown;
    while (height_of(s, s->talk.column) > limit || high - low > 24u) {
        uint32_t n = low + (high - low) / 2u;
        while (n > low && ((uint8_t)s->text[n] & 0xC0u) == 0x80u) --n;
        if (n == low) break;
        cart_ui_put_text(&s->ui.w, p->words, CART_UI_PROP_TEXT, s->text, n);
        if (commit(s) != CART_OK) return false;
        if (height_of(s, s->talk.column) > limit) high = n;
        else low = n;
    }
    if (low == 0u) return true; /* so low a screen shows what it can */
    cart_ui_put_text(&s->ui.w, p->words, CART_UI_PROP_TEXT, s->text, low);
    p->shown = low;
    return commit(s) == CART_OK;
}

/* As many as there is room for; the last one may go on on the next page. */
static cart_err_t show_talk(state_t *s)
{
    talk_t *t = &s->talk;
    const bool replies = t->at.thought != NONE;
    cart_text_t title = cart_text(s->text, sizeof(s->text));
    cart_text_add(&title, replies ? "回复 · " : "大家的想法 · ");
    cart_text_u32(&title, t->page.total);
    const uint32_t sheet = talk_sheet(s, s->text);
    t->column = add(s, sheet, CART_UI_COLUMN, NULL);
    cart_ui_set(&s->ui, t->column, CART_UI_PROP_GAP, 8u);
    cart_err_t err = commit(s);
    if (err != CART_OK) return err;
    const uint32_t limit = (uint32_t)height_of(s, s->screen) * 62u / 100u;
    place_t to = t->at;
    for (uint32_t i = 0u; i < SHOWN && to.item < t->page.count; ++i) {
        piece_t p;
        if (!put_piece(s, to.item, to.offset, &p)) return CART_ERR_FAULT;
        if (height_of(s, t->column) > limit) {
            if (i != 0u) { /* whole on the next page */
                cart_ui_remove(&s->ui, p.who);
                cart_ui_remove(&s->ui, p.words);
                break;
            }
            if (!shorten(s, &p, limit)) return CART_ERR_FAULT;
        }
        if (p.shown < p.left) {
            to.offset = (uint16_t)(to.offset + p.shown);
            break;
        }
        if (!replies && p.replies != 0u) {
            cart_text_t n = cart_text(s->text, sizeof(s->text));
            cart_text_add(&n, "看 ");
            cart_text_u32(&n, p.replies);
            cart_text_add(&n, " 条回复");
            t->reply[i] = add(s, t->column, CART_UI_ROW_BTN, s->text);
            t->whose[i] = to.from + to.item;
        }
        to.offset = 0u;
        ++to.item;
    }
    t->after = to;
    if (to.item >= t->page.count) t->after = (place_t){to.thought, t->page.next, t->page.next != 0u ? 0u : NONE16, 0u};
    if (t->page.count == 0u) (void)add(s, t->column, CART_UI_TEXT, "这里还没有人写想法");
    const uint32_t row = add(s, sheet, CART_UI_ROW, NULL);
    if (t->deep != 0u) t->prev = add(s, row, CART_UI_ROW_BTN, t->back[t->deep - 1u].thought == t->at.thought ? "上一页" : "返回");
    if (t->after.item != NONE16) t->next = add(s, row, CART_UI_ROW_BTN, "下一页");
    t->close = add(s, row, CART_UI_ROW_BTN, "关闭");
    return commit(s);
}

static cart_err_t go_talk(state_t *s)
{
    talk_t *t = &s->talk;
    if (t->blob != CART_HANDLE_INVALID && t->have.thought == t->at.thought && t->have.from == t->at.from) return show_talk(s);
    if (t->request != 0u) return CART_OK; /* asked when that is answered */
    const bool replies = t->at.thought != NONE;
    const uint32_t v[3] = {t->mark, replies ? t->at.thought : t->at.from, t->at.from};
    t->have = t->at;
    drop_blob(t);
    t->request = ask(s, replies ? CART_WEREAD_OP_REPLIES : CART_WEREAD_OP_THOUGHTS, v, replies ? 3u : 2u);
    return talk_line(s, t->request != 0u ? "正在读取…" : "内存不足");
}

static cart_err_t open_talk(state_t *s, uint32_t mark)
{
    close_talk(s);
    s->talk.mark = mark;
    cart_reader_menu_style(&s->menu, &s->view); /* as large as the book */
    s->talk.at = (place_t){NONE, 0u, 0u, 0u};
    return go_talk(s);
}

static cart_err_t heard(state_t *s, const cart_event_t *ev)
{
    talk_t *t = &s->talk;
    t->request = 0u;
    cart_handle_t h = ev->handle;
    if (t->sheet == 0u || t->have.thought != t->at.thought || t->have.from != t->at.from) {
        if (h != CART_HANDLE_INVALID) (void)cart_handle_drop(h);
        return t->sheet != 0u ? go_talk(s) : CART_OK;
    }
    if (ev->arg1 != CART_OK || h == CART_HANDLE_INVALID || !cart_weread_page_decode(ev->payload, ev->payload_len, &t->page)) {
        if (h != CART_HANDLE_INVALID) (void)cart_handle_drop(h);
        return talk_line(s, explain(ev->arg1 != CART_OK ? (cart_err_t)ev->arg1 : CART_ERR_FAULT));
    }
    t->blob = h;
    return show_talk(s);
}

static cart_err_t enter(state_t *s, place_t to)
{
    talk_t *t = &s->talk;
    if (t->deep == DEEP) memmove(&t->back[0], &t->back[1], --t->deep * sizeof(t->back[0]));
    t->back[t->deep++] = t->at;
    t->at = to;
    return go_talk(s);
}

/* False if the event is for somebody else. */
static bool talk_event(state_t *s, const cart_ui_event_t *e, cart_err_t *err)
{
    talk_t *t = &s->talk;
    if (t->sheet == 0u || e->node_id == 0u) return false;
    if (!pressed(e, t->sheet)) return false;
    if (e->node_id == t->sheet || e->node_id == t->close) {
        close_talk(s);
        *err = commit(s);
        return true;
    }
    if (e->node_id == t->next) {
        *err = enter(s, t->after);
        return true;
    }
    if (e->node_id == t->prev) {
        t->at = t->back[--t->deep];
        *err = go_talk(s);
        return true;
    }
    for (uint32_t i = 0u; i < SHOWN; ++i) {
        if (e->node_id != t->reply[i]) continue;
        *err = enter(s, (place_t){t->whose[i], 0u, 0u, 0u});
        return true;
    }
    return false;
}

/* ---- The book ---- */

static cart_err_t failed(state_t *s, const char *text)
{
    const bool page = s->view.page != CART_HANDLE_INVALID;
    return show_card(s, "无法打开", text, s->missing ? "再试一次" : NULL, page ? "返回" : "返回书架");
}

static cart_err_t open_view(state_t *s)
{
    const cart_reader_source_t source = {
        .kind = CART_READER_SOURCE_URI, .uri = (const uint8_t *)s->book, .uri_len = (uint16_t)strlen(s->book)
    };
    const cart_err_t err = cart_reader_ui_open(&s->view, &s->ui, s->canvas, s->reader, &source, NULL);
    s->waiting = err == CART_ERR_BUSY;
    return s->waiting || err == CART_OK ? CART_OK : failed(s, explain(err));
}

static void set_reading(state_t *s, bool on)
{
    if (s->bar) cart_ui_set(&s->ui, s->screen, CART_UI_PROP_FULL_SCREEN, on ? CART_UI_FULL_FIRST : CART_UI_FULL_NEVER);
    cart_ui_text(&s->ui, s->screen, CART_UI_PROP_SCENE, on ? "reading" : "");
}

static cart_err_t open_book(state_t *s)
{
    remove_card(s);
    set_reading(s, true);
    if (s->page != 0u) cart_ui_remove(&s->ui, s->page);
    s->page = s->title = s->list = s->more = 0u;
    s->where = BOOK;
    s->ahead = s->marked = 0u;
    s->missing = false;
    s->canvas = add(s, s->screen, CART_UI_CANVAS, NULL);
    cart_reader_marks_attach(&s->marks, &s->ui, s->canvas);
    const cart_err_t err = commit(s);
    return err == CART_OK ? open_view(s) : err;
}

static cart_err_t leave_book(state_t *s)
{
    close_talk(s);
    cart_reader_marks_detach(&s->marks, &s->ui);
    cart_reader_menu_hide(&s->menu, &s->ui);
    cart_reader_ui_close(&s->view);
    s->shelf = s->load = s->others = 0u;
    close_sheet(s);
    if (s->canvas != 0u) cart_ui_remove(&s->ui, s->canvas);
    s->canvas = 0u;
    s->waiting = s->missing = false;
    set_reading(s, false);
    (void)tell(s, CART_WEREAD_OP_DOWNLOAD, 0u);
    look(s);
    return show_shelf(s);
}

static const char *load_text(state_t *s)
{
    cart_text_t t = cart_text(s->text, sizeof(s->text));
    cart_text_add(&t, (s->now.flags & CART_WEREAD_DOWNLOADING) != 0u ? "停止下载 " : s->now.ready == s->now.chapters ? "已下载 " : "下载全书 ");
    cart_text_u32(&t, s->now.ready);
    cart_text_add(&t, "/");
    cart_text_u32(&t, s->now.chapters);
    return s->text;
}

static void show_menu(state_t *s)
{
    if (s->menu.sheet != 0u || s->card != 0u || s->talk.sheet != 0u || s->sheet != 0u ||
        cart_reader_menu_show(&s->menu, &s->ui, &s->view, s->screen) != CART_OK) {
        return;
    }
    cart_reader_marks_menu(&s->marks, &s->ui, &s->view, &s->menu);
    s->shelf = add(s, s->menu.actions, CART_UI_ROW_BTN, "书架");
    (void)commit(s);
}

/* Of the book, and what there is for this one. */
static cart_err_t show_more(state_t *s)
{
    if (cart_reader_menu_more(&s->menu, &s->ui, &s->view, s->screen) != CART_OK) return CART_OK;
    look(s);
    s->others = add(s, s->menu.rows, CART_UI_SWITCH_ROW, "看大家的想法");
    cart_ui_set(&s->ui, s->others, CART_UI_PROP_VALUE, (s->now.flags & CART_WEREAD_THOUGHTS) != 0u ? 1u : 0u);
    s->load = add(s, s->menu.actions, CART_UI_ROW_BTN, load_text(s));
    return commit(s);
}

/* News may be faster than the page they are about. */
static void redraw(state_t *s)
{
    if (s->marked == 0u || s->view.status != CART_READER_UI_READY || s->view.missing || s->view.request != 0u) return;
    const bool here = s->marked == s->view.at.start.chapter + 1u;
    s->marked = 0u;
    if (here) (void)cart_reader_ui_go_to(&s->view, s->view.at.start);
}

/* False if the event is for somebody else. */
static bool menu_event(state_t *s, const cart_ui_event_t *e, cart_err_t *err)
{
    const bool click = e->kind == CART_UI_EV_CLICK;
    if (s->menu.sheet == 0u || e->node_id == 0u) return false;
    if (!s->menu.in_more) {
        if (e->node_id != s->shelf && e->node_id != s->menu.more) return false;
        if (click) *err = e->node_id == s->shelf ? leave_book(s) : show_more(s);
    } else if (e->node_id == s->load) {
        const bool stop = (s->now.flags & CART_WEREAD_DOWNLOADING) != 0u;
        if (!click || (!stop && s->now.ready == s->now.chapters)) return true;
        (void)tell(s, CART_WEREAD_OP_DOWNLOAD, stop ? 0u : 1u);
        look(s);
        cart_ui_text(&s->ui, s->load, CART_UI_PROP_TEXT, load_text(s));
        *err = commit(s);
    } else if (e->node_id == s->others) {
        if (e->kind != CART_UI_EV_TOGGLE_CHANGED) return true;
        (void)tell(s, CART_WEREAD_OP_SHOW_THOUGHTS, e->value != 0 ? 1u : 0u);
        s->marked = s->view.at.start.chapter + 1u;
    } else {
        return false;
    }
    return true;
}

/* The chapter that is missing, or else the one after this, so that nobody has to wait. */
static cart_err_t fetch(state_t *s)
{
    if (s->where != BOOK) return CART_OK;
    if (s->view.missing && !s->missing) {
        s->missing = true;
        cart_reader_menu_hide(&s->menu, &s->ui);
        const cart_err_t err = show_card(s, "正在下载", "这一章马上就好", NULL, s->view.page != CART_HANDLE_INVALID ? "返回" : "返回书架");
        if (err != CART_OK) return err;
    }
    if (s->fetching != 0u) return CART_OK;
    uint32_t want = s->view.asked.chapter;
    if (!s->missing) {
        want = s->view.at.start.chapter + 1u;
        if (s->view.status != CART_READER_UI_READY || want == s->ahead || want >= s->now.chapters) return CART_OK;
        s->ahead = want;
    } else if (s->card_go != 0u) {
        return CART_OK; /* failed, and not to be tried again by itself */
    }
    s->fetched = want;
    s->fetching = ask(s, CART_WEREAD_OP_FETCH, &want, 1u);
    return s->fetching != 0u || !s->missing ? CART_OK : failed(s, explain(CART_ERR_NOMEM));
}

static cart_err_t fetched(state_t *s, cart_err_t err)
{
    s->fetching = 0u;
    if (s->where != BOOK || !s->missing || s->fetched != s->view.asked.chapter) return CART_OK; /* fetch() asks for the right one */
    if (err != CART_OK) return failed(s, explain(err));
    s->missing = false;
    remove_card(s);
    err = commit(s);
    if (err == CART_OK) (void)cart_reader_ui_go_to(&s->view, s->view.asked);
    return err;
}

/* ---- Events ---- */

static cart_err_t follow(state_t *s)
{
    const uint32_t books = s->now.books;
    look(s);
    const bool in = s->now.login == CART_WEREAD_IN;
    if (!in) {
        if (s->where == BOOK) return CART_OK; /* read on; back on the shelf it will show */
        return s->where == LOGIN ? follow_login(s) : show_login(s, CART_HANDLE_INVALID);
    }
    if (!s->fresh) {
        s->fresh = true;
        refresh(s);
    }
    if (s->where == LOGIN || s->where == NOWHERE) return show_shelf(s);
    if (s->opening != 0u && !s->contents && (s->now.flags & CART_WEREAD_CONTENTS) != 0u) {
        s->contents = true;
        return show_card(s, "正在打开", "第一次打开要先取目录", NULL, NULL);
    }
    if (s->where == SHELF && books != s->now.books && s->refreshing == 0u) return show_shelf(s);
    if (s->where == BOOK && s->menu.in_more) {
        cart_ui_text(&s->ui, s->load, CART_UI_PROP_TEXT, load_text(s));
        return commit(s);
    }
    return CART_OK;
}

static cart_err_t start(state_t *s)
{
    uint16_t ui = 0u;
    cart_err_t err = cart_svc_bind(CART_UI_SERVICE, CART_UI_VERSION, &ui);
    if (err == CART_OK) err = cart_svc_bind(CART_READER_SERVICE, CART_READER_VERSION, &s->reader);
    if (err == CART_OK) err = cart_svc_bind(CART_WEREAD_SERVICE, CART_WEREAD_VERSION, &s->weread);
    if (err != CART_OK) return err;
    cart_ui_init(&s->ui, ui, s->batch, sizeof(s->batch));
    cart_ui_metrics_t m;
    s->bar = cart_ui_metrics(&s->ui, &m) == CART_OK && (m.caps & (uint32_t)CART_UI_CAP_STATUS_BAR) != 0u;
    s->screen = add(s, 0u, CART_UI_SCREEN, NULL);
    return follow(s);
}

static cart_err_t answered(state_t *s, const cart_event_t *ev, bool *mine)
{
    const cart_err_t err = (cart_err_t)ev->arg1;
    const uint32_t id = ev->arg0;
    *mine = true;
    if (id == 0u) {
        *mine = false;
    } else if (id == s->logging) {
        s->logging = 0u;
        look(s);
        cart_handle_t code = ev->handle;
        if (err != CART_OK) s->now.login = CART_WEREAD_FAILED;
        const cart_err_t shown = s->where == LOGIN ? show_login(s, err == CART_OK ? code : CART_HANDLE_INVALID) : CART_OK;
        if (code != CART_HANDLE_INVALID) (void)cart_handle_drop(code);
        return shown;
    } else if (id == s->refreshing) {
        const uint32_t books = s->now.books;
        s->refreshing = 0u;
        s->err = err;
        look(s);
        if (s->where == SHELF && s->sheet == 0u && s->opening == 0u && s->card == 0u) return renew_shelf(s, books);
    } else if (id == s->opening) {
        s->opening = 0u;
        if (s->where != SHELF) return CART_OK;
        look(s);
        return err == CART_OK ? open_book(s) : show_card(s, "无法打开", explain(err), NULL, "返回");
    } else if (id == s->leaving) {
        s->leaving = 0u;
        return follow(s);
    } else if (id == s->fetching) {
        return fetched(s, err);
    } else if (id == s->talk.request) {
        return heard(s, ev);
    } else {
        *mine = false;
    }
    return CART_OK;
}

static cart_err_t shelf_event(state_t *s, const cart_ui_event_t *e)
{
    if (e->kind == CART_UI_EV_LIST_REQUEST_RANGE && e->node_id == s->list) return fill(s, e->start, e->count);
    if (!pressed(e, s->sheet) || e->node_id == 0u) return CART_OK;
    if (e->node_id == s->more) return show_account(s);
    if (e->node_id == s->update) {
        close_sheet(s);
        refresh(s);
        cart_ui_text(&s->ui, s->title, CART_UI_PROP_TEXT, s->refreshing != 0u ? "书架 · 正在更新" : "书架");
        return commit(s);
    }
    if (e->node_id == s->sheet || e->node_id == s->hide) {
        close_sheet(s);
        return commit(s);
    }
    if (e->node_id == s->log_in) {
        close_sheet(s);
        return log_in(s);
    }
    if (e->node_id == s->log_out) {
        close_sheet(s);
        s->leaving = ask(s, CART_WEREAD_OP_LOGOUT, NULL, 0u);
        s->fresh = false;
        s->first = 0u;
        return commit(s);
    }
    for (uint32_t i = 0u; s->list != 0u && i < ROWS; ++i) {
        if (e->node_id == s->row[i]) return open_selected(s, i);
    }
    return CART_OK;
}

static cart_err_t cancel_login(state_t *s)
{
    (void)cart_svc_call(s->weread, CART_WEREAD_OP_CANCEL_LOGIN, NULL, 0u, NULL, NULL);
    return follow(s);
}

static cart_err_t book_event(state_t *s, const cart_event_t *ev, const cart_ui_event_t *e)
{
    cart_err_t err = CART_OK;
    if (e && (talk_event(s, e, &err) || menu_event(s, e, &err))) return err;
    if (s->talk.sheet == 0u && s->card == 0u && s->sheet == 0u) {
        const cart_reader_marks_result_t marks = cart_reader_marks_event(&s->marks, &s->ui, &s->view, &s->menu, s->screen, ev);
        if (marks == CART_READER_MARKS_OTHERS) return open_talk(s, s->marks.others);
        if (marks == CART_READER_MARKS_BACK) return leave_book(s);
        if (marks == CART_READER_MARKS_MIDDLE) show_menu(s);
        if (marks != CART_READER_MARKS_NONE) return CART_OK;
    }
    if (cart_reader_menu_event(&s->menu, &s->ui, &s->view, s->screen, ev)) return CART_OK;
    if (cart_reader_ui_event(&s->view, ev)) {
        if (s->waiting) return open_view(s);
        if (s->view.status == CART_READER_UI_FAILED && s->card == 0u) return failed(s, explain(s->view.err));
        return CART_OK;
    }
    if ((ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_MENU) ||
        (e && e->kind == CART_UI_EV_CLICK && e->node_id == s->canvas)) {
        show_menu(s);
    }
    return CART_OK;
}

static cart_err_t card_event(state_t *s, const cart_ui_event_t *e)
{
    if (!pressed(e, s->card)) return CART_OK;
    if (e->node_id == s->card_go) { /* fetch() goes on from here */
        return show_card(s, "正在下载", "这一章马上就好", NULL, s->view.page != CART_HANDLE_INVALID ? "返回" : "返回书架");
    }
    if (s->card_leave == 0u || (e->node_id != s->card_leave && e->node_id != s->card)) return CART_OK;
    if (s->where == BOOK && s->view.page == CART_HANDLE_INVALID) return e->node_id == s->card_leave ? leave_book(s) : CART_OK;
    s->missing = s->view.missing = false; /* the page before is good enough */
    remove_card(s);
    return commit(s);
}

static bool is_on_card(const state_t *s, uint32_t node)
{
    return s->card != 0u && node != 0u && (node == s->card || node == s->card_go || node == s->card_leave);
}

/* *leave: nothing is left to go back to. */
static cart_err_t back(state_t *s, bool *leave)
{
    if (s->talk.sheet != 0u) {
        close_talk(s);
        return commit(s);
    }
    if (s->where == BOOK && s->sheet == 0u) return leave_book(s);
    if (s->sheet != 0u || (s->card != 0u && s->card_leave != 0u)) {
        close_sheet(s);
        remove_card(s);
        return commit(s);
    }
    if (s->where == LOGIN && s->now.name[0] != '\0') return cancel_login(s);
    *leave = true;
    return CART_OK;
}

static cart_err_t take(state_t *s, const cart_event_t *ev, bool *leave)
{
    cart_ui_event_t e;
    cart_weread_news_t news;
    uint32_t chapter;
    bool mine = false;
    const bool touch = cart_ui_event_decode(ev, s->ui.svc_id, &e);
    if (ev->type == CART_EV_ASYNC_DONE) {
        const cart_err_t err = answered(s, ev, &mine);
        if (mine) return err;
    }
    if (cart_weread_news_decode(ev, s->weread, &news, &chapter)) {
        if (news == CART_WEREAD_NEWS_STATE) return follow(s);
        if (s->where == BOOK && (chapter == s->view.at.start.chapter || chapter == s->view.asked.chapter)) s->marked = chapter + 1u;
        return CART_OK;
    }
    if (touch && is_on_card(s, e.node_id)) return card_event(s, &e);
    if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_BACK && s->menu.sheet == 0u && s->marks.sheet == 0u) return back(s, leave);
    if (s->where == BOOK) return book_event(s, ev, touch ? &e : NULL);
    if (cart_reader_ui_event(&s->view, ev) || !touch) return CART_OK; /* a late answer */
    if (s->where == SHELF) return shelf_event(s, &e);
    if (e.kind != CART_UI_EV_CLICK || e.node_id == 0u) return CART_OK;
    if (e.node_id == s->again) return log_in(s);
    return e.node_id == s->back ? cancel_login(s) : CART_OK;
}

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    bool leave = false;
    if (!ev) return CART_APP_WAIT;
    if (ev->type == CART_EV_APP_START) return start(s) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
    cart_err_t err = take(s, ev, &leave);
    if (leave) return CART_APP_EXIT;
    if (err == CART_OK) err = fetch(s);
    if (s->where == BOOK) redraw(s);
    return err == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
}

const cart_app_entry_t app_weread = {sizeof(state_t), on_event};
