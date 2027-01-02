/* Marks, notes and bookmarks: chosen with a finger, drawn, kept in a file as
 * InkBook has it, found again in a changed text, and never lost on the way. */
#include "book_card.h"

enum { SEL = 3u, MK = 4u, LIST = 5u };

/* ---- What an application asks for ---- */

static cart_reader_selection_t pick(cart_handle_t doc, cart_reader_select_t how, int x, int y)
{
    uint8_t req[CART_READER_SELECT_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_select_encode(&w, doc, how, (int16_t)x, (int16_t)y);
    assert(drv_start(SEL, CART_READER_OP_SELECT, req, w.len) == CART_OK);
    wait_for(SEL);
    cart_reader_selection_t s;
    const drv_result_t *r = drv_result(SEL);
    assert(r->err == CART_OK && cart_reader_selection_decode(r->payload, r->len, &s));
    return s;
}

static cart_err_t mark(cart_handle_t doc, uint32_t *id, uint16_t style, const char *note)
{
    static uint8_t req[CART_READER_MARK_HEAD_SIZE + CART_READER_NOTE_MAX];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    const cart_reader_mark_req_t q = {
        .doc = doc, .mark = *id, .style = style, .note = (const uint8_t *)note,
        .note_len = note ? (uint16_t)strlen(note) : CART_READER_KEEP
    };
    cart_reader_mark_req_encode(&w, &q);
    assert(!w.bad);
    const cart_err_t err = drv_start(MK, CART_READER_OP_MARK, req, w.len);
    if (err != CART_OK) return err;
    wait_for(MK);
    const drv_result_t *r = drv_result(MK);
    if (r->err != CART_OK) return r->err;
    cart_rd_t rd = cart_rd_init(r->payload, r->len);
    *id = cart_rd_u32(&rd);
    assert(cart_rd_done(&rd) && *id != 0u);
    return CART_OK;
}

static cart_err_t pair(cart_handle_t doc, uint16_t op, uint32_t v)
{
    uint8_t req[8];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_pair_encode(&w, doc, v);
    const cart_err_t err = drv_start(MK, op, req, w.len);
    if (err != CART_OK) return err;
    wait_for(MK);
    return drv_result(MK)->err;
}

static const char *note_of(cart_handle_t doc, uint32_t id)
{
    static char text[17000];
    assert(pair(doc, CART_READER_OP_GET_NOTE, id) == CART_OK);
    const cart_handle_t h = drv_result(MK)->handle;
    if (h == CART_HANDLE_INVALID) return NULL;
    const cart_blob_desc_t *b = (const cart_blob_desc_t *)cart_handle_get(env.host, h, CART_TYPE_BLOB);
    assert(b && b->len < sizeof(text));
    memcpy(text, b->data, b->len);
    text[b->len] = '\0';
    drv_drop(h);
    return text;
}

static uint32_t list(cart_handle_t doc, uint32_t from, cart_reader_mark_t *out, uint16_t limit, uint32_t *total)
{
    uint8_t req[CART_READER_TOC_REQ_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_toc_req_encode(&w, &(cart_reader_toc_req_t){.doc = doc, .offset = from, .limit = limit});
    assert(drv_start(LIST, CART_READER_OP_GET_MARKS, req, w.len) == CART_OK);
    wait_for(LIST);
    const drv_result_t *r = drv_result(LIST);
    cart_reader_marks_head_t h;
    assert(r->err == CART_OK && cart_reader_marks_head_decode(r->payload, r->len, &h));
    const cart_blob_desc_t *b = (const cart_blob_desc_t *)cart_handle_get(env.host, r->handle, CART_TYPE_BLOB);
    assert(b && b->len == h.count * CART_READER_MARK_SIZE && h.end == (h.next_offset >= h.total));
    cart_rd_t rd = cart_rd_init(b->data, b->len);
    for (uint32_t i = 0u; i < h.count; ++i) assert(cart_reader_mark_decode(&rd, &out[i]));
    drv_drop(r->handle);
    if (total) *total = h.total;
    return h.count;
}

/* ---- The file, read by other means than those that wrote it ---- */

typedef struct {
    char    path[512];
    uint8_t data[64u * 1024u];
    size_t  n;
    uint32_t bad, tmp;
} file_t;

static uint32_t le(const uint8_t *p, uint32_t n)
{
    uint32_t v = 0u;
    while (n-- != 0u) v = v << 8 | p[n];
    return v;
}
static void set32(uint8_t *p, uint32_t v)
{
    for (uint32_t i = 0u; i < 4u; ++i) p[i] = (uint8_t)(v >> 8u * i);
}
static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    uint32_t c = UINT32_MAX;
    for (; n != 0u; --n) {
        c ^= *p++;
        for (uint32_t i = 0u; i < 8u; ++i) c = c >> 1 ^ (c & 1u ? 0xEDB88320u : 0u);
    }
    return ~c;
}

static void file_it(const char *path, bool dir, void *ctx)
{
    file_t *f = (file_t *)ctx;
    const char *end = path + strlen(path) - 4u;
    if (dir || strcmp(end, ".ikp") == 0) return;
    if (strcmp(end, ".bad") == 0) ++f->bad;
    else if (strcmp(end, ".ikn") != 0) ++f->tmp;
    if (strcmp(end, ".ikn") != 0) return;
    strcpy(f->path, path);
    FILE *h = fopen(path, "rb");
    assert(h);
    f->n = fread(f->data, 1u, sizeof(f->data), h);
    assert(feof(h) && fclose(h) == 0);
}

static file_t *load(void)
{
    static file_t f;
    memset(&f, 0, sizeof(f));
    each_file("/cartos", file_it, &f);
    return &f;
}

static file_t *notes(void)
{
    file_t *f = load();
    const uint8_t *d = f->data;
    assert(f->n >= 32u && memcmp(d, "IKU1", 4u) == 0 && le(d + 4, 2u) == 1u && le(d + 6, 2u) == 2u && f->tmp == 0u);
    assert(le(d + 0x10, 4u) == f->n - 32u && le(d + 0x14, 4u) == crc32_of(d + 32, f->n - 32u));
    return f;
}

static void save(file_t *f)
{
    set32(f->data + 0x10, (uint32_t)f->n - 32u);
    set32(f->data + 0x14, crc32_of(f->data + 32u, f->n - 32u));
    FILE *h = fopen(f->path, "wb");
    assert(h && fwrite(f->data, 1u, f->n, h) == f->n && fclose(h) == 0);
}

static uint8_t *record(file_t *f, uint32_t nth)
{
    uint8_t *p = f->data + 32;
    assert(nth < le(f->data + 12, 4u));
    while (nth-- != 0u) p += 4u + le(p, 4u);
    return p;
}

/* The fields of a record, which must be in order. */
static uint8_t *get(uint8_t *rec, uint32_t tag, uint32_t *len)
{
    uint8_t *found = NULL;
    uint32_t last = 0u;
    const uint8_t *end = rec + 4u + le(rec, 4u);
    for (uint8_t *p = rec + 4; p < end; p += 4u + le(p + 2, 2u)) {
        assert(le(p, 2u) > last);
        last = le(p, 2u);
        if (last != tag) continue;
        found = p + 4;
        if (len) *len = le(p + 2, 2u);
    }
    return found;
}
static bool is(uint8_t *rec, uint32_t tag, const char *text)
{
    uint32_t len = 0u;
    const uint8_t *p = get(rec, tag, &len);
    return p && len == strlen(text) && memcmp(p, text, len) == 0;
}

/* Of the anchor that begins a record: uid, chapter, offset, size, sum. */
static uint8_t *anchor(uint8_t *rec, uint32_t tag) { return get(rec, 2u, NULL) + 8u * (tag - 1u) + 4u; }

/* ---- Finding words ---- */

static struct { int x, y; } spot;

/* A point on a word of this many bytes at this place. */
static cart_reader_selection_t word(cart_handle_t doc, uint32_t offset, uint32_t length)
{
    for (int y = 4; y < (int)H; y += 8) {
        for (int x = 4; x < (int)W; x += 6) {
            const cart_reader_selection_t s = pick(doc, CART_READER_SELECT_WORD, x, y);
            if (s.at.offset != offset || s.length != length || y < s.top || y >= s.bottom) continue;
            spot.x = x;
            spot.y = y;
            return s;
        }
    }
    assert(false);
    return (cart_reader_selection_t){0};
}

/* "First & best\nOne\xC2\xA0two three, four。\nRight side\n..." */
#define AT_BEST  8u
#define AT_THREE 22u
#define AT_FOUR  29u

static void clear(cart_handle_t doc) { (void)pick(doc, CART_READER_SELECT_CLEAR, 0, 0); }

static void test_select(void)
{
    clear_shelf();
    boot(true);
    const cart_handle_t doc = open_book("book.epub");
    mod_ibreader_hold(mod, true);
    const shown_t plain = page(doc, 1u, 0u);
    assert((plain.at.flags & CART_READER_PAGE_MARKS) == 0u);
    assert(pick(doc, CART_READER_SELECT_LOOK, 100, 100).mark == 0u);
    cart_reader_selection_t s = word(doc, AT_THREE, 5u);
    assert(s.at.chapter == 1u && s.mark == 0u && s.top < s.bottom);
    const int x3 = spot.x, y3 = spot.y;
    const shown_t one = page(doc, 1u, 0u);
    assert(one.look != plain.look && one.dark > plain.dark);
    (void)word(doc, AT_FOUR, 4u);
    const int x4 = spot.x, y4 = spot.y;
    (void)word(doc, AT_BEST, 4u);
    const int xb = spot.x, yb = spot.y;
    /* On from the word, forward and back; the word itself stays in. */
    (void)pick(doc, CART_READER_SELECT_WORD, x3, y3);
    s = pick(doc, CART_READER_SELECT_EXTEND, x4, y4);
    assert(s.at.offset == AT_THREE && s.length == AT_FOUR + 4u - AT_THREE);
    s = pick(doc, CART_READER_SELECT_EXTEND, xb, yb);
    assert(s.at.offset == AT_BEST && s.length == AT_THREE + 5u - AT_BEST);
    /* The end nearer to the finger is the one that moves. */
    (void)pick(doc, CART_READER_SELECT_GRAB, x3, y3);
    s = pick(doc, CART_READER_SELECT_EXTEND, x4, y4);
    assert(s.at.offset == AT_BEST && s.length == AT_FOUR + 4u - AT_BEST);
    (void)pick(doc, CART_READER_SELECT_GRAB, xb, yb);
    s = pick(doc, CART_READER_SELECT_EXTEND, x3, y3);
    assert(s.at.offset == AT_THREE && s.length == AT_FOUR + 4u - AT_THREE);
    clear(doc);
    assert(page(doc, 1u, 0u).look == plain.look);
    /* A page made ahead does not show what was selected meanwhile, nor lack it. */
    const shown_t later = page(doc, 2u, 0u);
    (void)page(doc, 1u, 0u);
    (void)word(doc, AT_THREE, 5u);
    assert(page(doc, 2u, 0u).look == later.look && page(doc, 1u, 0u).look == one.look);
    /* A picture has no words. */
    (void)page(doc, 0u, 0u);
    assert(pick(doc, CART_READER_SELECT_WORD, 200, 200).length == 0u);
    clear(doc);
    finish();
    assert(load()->n == 0u);
}

static void test_marks(void)
{
    clear_shelf();
    ids = 0u;
    boot(true);
    cart_handle_t doc = open_book("book.epub");
    const shown_t plain = page(doc, 1u, 0u);
    uint64_t looks[4];
    uint32_t id = 0u;
    assert(mark(doc, &id, CART_READER_LINE, NULL) == CART_ERR_INVALID); /* nothing selected */
    (void)word(doc, AT_THREE, 5u);
    assert(mark(doc, &id, CART_READER_LINE, NULL) == CART_OK && id == 1u);
    for (uint16_t i = 0u; i < 4u; ++i) {
        assert(mark(doc, &id, i, NULL) == CART_OK && id == 1u);
        const shown_t s = page(doc, 1u, 0u);
        assert((s.at.flags & CART_READER_PAGE_MARKS) != 0u && s.look != plain.look);
        looks[i] = s.look;
        for (uint16_t k = 0u; k < i; ++k) assert(looks[k] != looks[i]);
    }
    cart_reader_selection_t s = pick(doc, CART_READER_SELECT_LOOK, spot.x, spot.y);
    assert(s.mark == 1u && s.at.offset == AT_THREE && s.length == 5u);
    assert(pick(doc, CART_READER_SELECT_LOOK, (int)W - 2, (int)H - 2).mark == 0u);

    file_t *f = notes();
    uint8_t *r = record(f, 0u);
    assert(le(f->data + 12, 4u) == 1u && get(r, 1u, NULL)[0] == 1u && get(r, 1u, NULL)[15] == 1u);
    assert(le(anchor(r, 1u), 4u) == 1u && le(anchor(r, 2u), 4u) == 1u && le(anchor(r, 3u), 4u) == AT_THREE);
    assert(le(get(r, 3u, NULL), 4u) == 5u && is(r, 4u, "three") && !get(r, 5u, NULL) && !get(r, 6u, NULL));
    assert(is(r, 7u, "First & best\nOne\xC2\xA0two ") && !get(r, 10u, NULL) && !get(r, 15u, NULL));
    uint32_t len = 0u;
    assert(memcmp(get(r, 8u, &len), ", four\xE3\x80\x82", 9u) == 0 && len >= 40u && len <= 48u);
    assert(get(r, 9u, NULL)[0] == 3u && le(get(r, 11u, NULL), 4u) == 1800000000u && le(get(r, 12u, NULL) + 4, 4u) == 1u);
    assert(le(get(r, 13u, NULL), 4u) == 5u && get(r, 14u, NULL)[0] == 0xA1u);

    /* Notes come and go. */
    assert(!note_of(doc, id) && mark(doc, &id, CART_READER_KEEP, "想法\n二") == CART_OK);
    const shown_t with = page(doc, 1u, 0u);
    assert(with.look != looks[3] && strcmp(note_of(doc, id), "想法\n二") == 0);
    static char longest[CART_READER_NOTE_MAX + 1u];
    memset(longest, 'x', sizeof(longest) - 1u);
    assert(mark(doc, &id, CART_READER_KEEP, longest) == CART_OK && strcmp(note_of(doc, id), longest) == 0);
    assert(mark(doc, &id, CART_READER_KEEP, "") == CART_OK && !note_of(doc, id));
    assert(page(doc, 1u, 0u).look == looks[3]);
    assert(mark(doc, &id, CART_READER_WAVE, "a") == CART_OK);

    /* A second one before it, and one in another chapter. */
    (void)word(doc, AT_BEST, 4u);
    uint32_t second = 0u, third = 0u;
    assert(mark(doc, &second, CART_READER_DASHES, "b") == CART_OK && second == 2u);
    (void)page(doc, 3u, 0u);
    for (int y = 200; pick(doc, CART_READER_SELECT_WORD, 200, y).length == 0u; ++y) assert(y < 300);
    (void)pick(doc, CART_READER_SELECT_EXTEND, 300, 500);
    assert(mark(doc, &third, CART_READER_REVERSE, NULL) == CART_OK && third == 3u);
    const uint64_t long_look = page(doc, 3u, 0u).look;
    cart_reader_mark_t m[8];
    uint32_t total = 0u;
    assert(list(doc, 0u, m, 8u, &total) == 3u && total == 3u);
    assert(m[0].mark == 2u && m[1].mark == 1u && m[2].mark == 3u && m[2].at.chapter == 3u && m[2].length > 100u);
    assert(strcmp(m[0].text, "best") == 0 && strcmp(m[0].note, "b") == 0 && m[0].style == CART_READER_DASHES);
    assert(m[1].flags == CART_READER_MARK_NOTE && m[2].flags == 0u && strlen(m[2].text) > 90u);
    assert(list(doc, 1u, m, 1u, &total) == 1u && m[0].mark == 1u && total == 3u && list(doc, 9u, m, 1u, &total) == 0u);
    const uint64_t both = page(doc, 1u, 0u).look;
    finish();

    /* The same after a start, also from the converted book, and in another size. */
    for (uint32_t i = 0u; i < 2u; ++i) {
        boot(true);
        doc = open_book("book.epub");
        assert(page(doc, 1u, 0u).look == both && page(doc, 3u, 0u).look == long_look);
        assert(strcmp(note_of(doc, 1u), "a") == 0);
        if (i == 0u) all_work();
        finish();
    }

    /* Gone, but for a sign that it was there. */
    boot(true);
    doc = open_book("book.epub");
    (void)page(doc, 1u, 0u);
    assert(pair(doc, CART_READER_OP_UNMARK, 1u) == CART_OK && pair(doc, CART_READER_OP_UNMARK, 1u) == CART_ERR_NOT_FOUND);
    id = 1u;
    assert(mark(doc, &id, CART_READER_LINE, NULL) == CART_ERR_NOT_FOUND);
    assert(pair(doc, CART_READER_OP_UNMARK, 2u) == CART_OK && pair(doc, CART_READER_OP_UNMARK, 99u) == CART_ERR_NOT_FOUND);
    assert(page(doc, 1u, 0u).look == plain.look && list(doc, 0u, m, 8u, &total) == 1u && m[0].mark == 3u);
    finish();
    f = notes();
    assert(le(f->data + 12, 4u) == 3u);
    r = record(f, 0u);
    for (uint32_t tag = 2u; tag <= 11u; ++tag) assert(!get(r, tag, NULL));
    assert(get(r, 1u, NULL)[0] == 1u && get(r, 15u, NULL)[0] == 1u && le(get(r, 13u, NULL), 4u) == 10u);
    boot(true);
    doc = open_book("book.epub");
    assert(page(doc, 1u, 0u).look == plain.look && page(doc, 3u, 0u).look == long_look);
    finish();
}

static void test_bookmarks(void)
{
    clear_shelf();
    boot(true);
    cart_handle_t doc = open_book("book.epub");
    (void)page(doc, 3u, 0u);
    const shown_t plain = render(doc, page(doc, 3u, 0u).at.next);
    for (uint32_t i = 0u; i < 2u; ++i) assert(pair(doc, CART_READER_OP_BOOKMARK, 1u) == CART_OK); /* one is enough */
    const shown_t s = render(doc, plain.at.start);
    assert((s.at.flags & CART_READER_PAGE_BOOKMARK) != 0u && (s.at.flags & CART_READER_PAGE_MARKS) == 0u);
    assert(s.look != plain.look && (page(doc, 3u, 0u).at.flags & CART_READER_PAGE_BOOKMARK) == 0u);
    cart_reader_mark_t m[4];
    assert(list(doc, 0u, m, 4u, NULL) == 1u && m[0].flags == CART_READER_MARK_BOOKMARK && m[0].length == 0u);
    assert(m[0].at.chapter == 3u && m[0].at.offset == plain.at.start.offset && m[0].text[0] != '\0');
    finish();
    file_t *f = notes();
    assert(le(f->data + 12, 4u) == 1u && le(get(record(f, 0u), 3u, NULL), 4u) == 0u && !get(record(f, 0u), 4u, NULL));
    boot(true);
    doc = open_book("book.epub");
    assert(render(doc, plain.at.start).look == s.look);
    assert(pair(doc, CART_READER_OP_BOOKMARK, 0u) == CART_OK && render(doc, plain.at.start).look == plain.look);
    assert(list(doc, 0u, m, 4u, NULL) == 0u);
    finish();
}

/* One mark on "three", a bookmark on chapter 3. Returns how the page looks. */
static uint64_t two_marks(uint64_t *out_plain)
{
    clear_shelf();
    boot(true);
    const cart_handle_t doc = open_book("book.epub");
    *out_plain = page(doc, 1u, 0u).look;
    (void)word(doc, AT_THREE, 5u);
    uint32_t id = 0u;
    assert(mark(doc, &id, CART_READER_LINE, "n") == CART_OK);
    const uint64_t look = page(doc, 1u, 0u).look;
    (void)page(doc, 3u, 0u);
    assert(pair(doc, CART_READER_OP_BOOKMARK, 1u) == CART_OK);
    finish();
    return look;
}

static void test_moved(void)
{
    uint64_t plain;
    const uint64_t look = two_marks(&plain);
    const file_t good = *notes();
    static file_t f;
    static const struct {
        uint32_t chapter;
        int      by;
        bool     exact, found;
    } c[] = {{1u, 0, true, true}, {1u, 30, true, true}, {1u, -9, true, true}, {1u, 0, false, false}};
    for (uint32_t i = 0u; i < sizeof(c) / sizeof(c[0]); ++i) {
        f = good;
        uint8_t *r = record(&f, 0u);
        set32(anchor(r, 3u), AT_THREE + (uint32_t)c[i].by);
        set32(anchor(r, 5u), 1u);
        if (!c[i].exact) get(r, 4u, NULL)[0] = 'T';
        save(&f);
        boot(true);
        const cart_handle_t doc = open_book("book.epub");
        cart_reader_mark_t m[4];
        assert(list(doc, 0u, m, 4u, NULL) == 2u && (m[0].flags & CART_READER_MARK_LOST) == 0u); /* not known yet */
        assert(page(doc, 1u, 0u).look == (c[i].found ? look : plain));
        assert(list(doc, 0u, m, 4u, NULL) == 2u && strcmp(m[0].note, "n") == 0);
        assert(((m[0].flags & CART_READER_MARK_LOST) != 0u) == !c[i].found);
        if (c[i].found) assert(m[0].at.offset == AT_THREE);
        finish();
        assert(notes()->n == f.n && memcmp(notes()->data, f.data, f.n) == 0);
    }
    /* A short one is not looked for elsewhere, a page full of words is. */
    for (uint32_t i = 0u; i < 2u; ++i) {
        f = good;
        uint8_t *r = record(&f, i);
        const uint32_t was = i == 0u ? 2u : 4u;
        set32(anchor(r, 1u), was);
        set32(anchor(r, 2u), was);
        set32(anchor(r, 5u), 1u);
        save(&f);
        boot(true);
        const cart_handle_t doc = open_book("book.epub");
        (void)page(doc, was, 0u); /* where it was: no longer */
        if (i == 0u) assert(page(doc, 1u, 0u).look == plain);
        else assert((page(doc, 3u, 0u).at.flags & CART_READER_PAGE_BOOKMARK) != 0u);
        finish();
    }
}

/* What this version does not know goes through its hands unharmed. */
static void test_foreign(void)
{
    uint64_t plain;
    (void)two_marks(&plain);
    const file_t good = *notes();
    static file_t f;
    /* A field to come, at the end of the first record, and a record without sense. */
    f = good;
    uint8_t *r = record(&f, 0u);
    const uint32_t size = le(r, 4u);
    memmove(r + 4u + size + 7u, r + 4u + size, f.n - (size_t)(r + 4u + size - f.data));
    memcpy(r + 4u + size, "\x4D\0\3\0abc", 7u);
    set32(r, size + 7u);
    f.n += 7u;
    memcpy(f.data + f.n, "\6\0\0\0\x58\0\2\0zz", 10u);
    f.n += 10u;
    set32(f.data + 12, 3u);
    save(&f);
    boot(true);
    cart_handle_t doc = open_book("book.epub");
    (void)page(doc, 1u, 0u);
    cart_reader_mark_t m[4];
    assert(list(doc, 0u, m, 4u, NULL) == 2u);
    uint32_t id = 1u;
    assert(mark(doc, &id, CART_READER_WAVE, "longer than it was") == CART_OK);
    assert(pair(doc, CART_READER_OP_UNMARK, 2u) == CART_OK && pair(doc, CART_READER_OP_UNMARK, 1u) == CART_OK);
    finish();
    file_t *now = notes();
    assert(is(record(now, 0u), 77u, "abc") && is(record(now, 2u), 88u, "zz") && le(now->data + 12, 4u) == 3u);

    /* A later version: nothing is shown, nothing is touched. */
    for (uint32_t i = 0u; i < 2u; ++i) {
        f = good;
        f.data[i == 0u ? 4 : 10] = (uint8_t)(i == 0u ? 2u : 1u);
        save(&f);
        boot(true);
        doc = open_book("book.epub");
        assert(page(doc, 1u, 0u).look == plain);
        (void)word(doc, AT_BEST, 4u);
        id = 0u;
        assert(mark(doc, &id, CART_READER_LINE, NULL) == CART_ERR_VERSION);
        assert(pair(doc, CART_READER_OP_BOOKMARK, 1u) == CART_ERR_VERSION);
        finish();
        now = load();
        assert(now->n == f.n && memcmp(now->data, f.data, f.n) == 0 && now->bad == 0u && now->tmp == 0u);
    }

    /* Damaged: put aside when there is a new one, not before. */
    f = good;
    f.data[f.n - 1u] ^= 1u;
    FILE *h = fopen(f.path, "wb");
    assert(h && fwrite(f.data, 1u, f.n, h) == f.n && fclose(h) == 0);
    boot(true);
    doc = open_book("book.epub");
    assert(page(doc, 1u, 0u).look == plain && load()->bad == 0u && load()->n == f.n);
    (void)word(doc, AT_BEST, 4u);
    id = 0u;
    assert(mark(doc, &id, CART_READER_LINE, NULL) == CART_OK && id == 1u);
    assert(load()->bad == 1u && le(notes()->data + 12, 4u) == 1u);
    finish();
}

/* Whatever fails, the file is the old one or the new one and the page agrees. */
static void test_failures(void)
{
    uint64_t plain;
    const uint64_t look = two_marks(&plain);
    const file_t good = *notes();
    for (uint32_t kind = 0u; kind < 2u; ++kind) {
        uint32_t failed = 0u;
        for (uint32_t at = 1u;; ++at) {
            boot(true);
            mod_ibreader_hold(mod, true);
            const cart_handle_t doc = open_book("book.epub");
            assert(page(doc, 1u, 0u).look == look);
            uint32_t id = 1u;
            card.err = CART_ERR_QUOTA;
            if (kind == 0u) card.fail_at = at;
            else heap_fail = at;
            const cart_err_t err = mark(doc, &id, CART_READER_REVERSE, "other");
            const bool through = kind == 0u ? card.fail_at != 0u : heap_fail != 0u;
            card.fail_at = heap_fail = 0u;
            if (err != CART_OK) {
                ++failed;
                assert(notes()->n == good.n && memcmp(notes()->data, good.data, good.n) == 0);
                assert(page(doc, 1u, 0u).look == look && strcmp(note_of(doc, 1u), "n") == 0);
            }
            assert(through ? err == CART_OK : true);
            finish();
            if (through) break;
            assert(err != CART_OK || kind == 1u);
            assert(at < 40u);
        }
        assert(failed > 3u);
        file_t f = good;
        save(&f);
    }
}

int main(void)
{
    strcpy(root, "/tmp/cartos-marks.XXXXXX");
    assert(mkdtemp(root));
    make_book("book.epub", (gen_epub_t){0});
    test_select();
    test_marks();
    test_bookmarks();
    test_moved();
    test_foreign();
    test_failures();
    each_file("", unlink_it, NULL);
    assert(rmdir(root) == 0);
    return 0;
}
