#include "rdr_priv.h"

#include "ikb/ikb_codec.h"

#include <string.h>

/* The .ikn of InkBook, docs/companion-formats.md there, sections 3, 4 and 6. In
 * memory there is only where each mark is; what it says stays in the file. Every
 * change writes the file anew with one record replaced or added, so that fields
 * and records this version does not know stay as they are. */
#define KIND   CART_IKU_NOTES
#define ENDING ".ikn"
#define STEP   4096u /* read and written at a time */

enum {
    N_ID = 1, N_START = 2, N_LENGTH = 3, N_EXACT = 4, N_TAIL = 5, N_CRC = 6, N_PREFIX = 7, N_SUFFIX = 8,
    N_STYLE = 9, N_NOTE = 10, N_CREATED = 11, N_UPDATED = 12, N_SEQUENCE = 13, N_DEVICE = 14, N_DELETED = 15
};
#define EXACT_MAX  4096u
#define ENDS_MAX   1024u /* of a longer one */
#define AROUND_MAX 48u
#define ACROSS_MIN 12u   /* bytes, to be looked for in other chapters */

static void *take(rdr_doc_t *d, size_t n) { return rdr_budget_alloc(&d->budget, n); }
static void  give(rdr_doc_t *d, void *p) { rdr_budget_free(&d->budget, p); }

static cart_err_t no_room(rdr_doc_t *d)
{
    const bool refused = d->budget.refused;
    d->budget.refused = false;
    return refused ? CART_ERR_QUOTA : CART_ERR_NOMEM;
}

static uint32_t number(cart_rd_t v, uint32_t bytes, bool *ok)
{
    const uint32_t n = bytes == 1u ? cart_rd_u8(&v) : cart_rd_u32(&v);
    if (!cart_rd_done(&v)) *ok = false;
    return n;
}

/* ---- Reading ---- */

typedef struct {
    rdr_doc_t *d;
    void      *file;
    uint32_t   size;
    uint32_t   from, have; /* what buf holds */
    uint8_t   *buf;        /* STEP bytes */
    cart_err_t err;
} window_t;

/* n bytes of the file, n <= STEP. NULL beyond the end and after an error. */
static const uint8_t *look_at(window_t *w, uint32_t at, uint32_t n)
{
    if (w->err != CART_OK || at > w->size || n > w->size - at) return NULL;
    if (at < w->from || at + n > w->from + w->have) {
        w->from = at;
        w->have = w->size - at < STEP ? w->size - at : STEP;
        w->err = w->d->files.read_at(w->d->files.ctx, w->file, at, w->buf, w->have);
        if (w->err != CART_OK) return NULL;
    }
    return w->buf + (at - w->from);
}

static uint32_t chapter_of(const rdr_doc_t *d, const rdr_anchor_t *a)
{
    if (a->chapter < d->chapters && rdr_doc_uid(d, a->chapter) == a->uid) return a->chapter;
    for (uint32_t i = 0u; i < d->chapters; ++i) {
        if (rdr_doc_uid(d, i) == a->uid) return i;
    }
    return a->chapter < d->chapters ? a->chapter : d->chapters - 1u;
}

/* The fields that say where the mark is. What cannot be read is left alone: DEAD. */
static void read_mark(window_t *w, rdr_mark_t *m)
{
    uint32_t at = m->at + 4u, seen = 0u;
    const uint32_t end = m->at + m->size;
    bool ok = true;
    rdr_anchor_t start = {0};
    while (at != end && ok) {
        const uint8_t *head = end - at >= 4u ? look_at(w, at, 4u) : NULL;
        if (!head) {
            ok = false;
            break;
        }
        const uint32_t tag = head[0] | (uint32_t)head[1] << 8, len = head[2] | (uint32_t)head[3] << 8;
        at += 4u;
        if (len > end - at) ok = false;
        if (tag != 0u && tag <= N_DELETED && (seen & 1u << tag) == 0u) {
            seen |= 1u << tag;
            const bool wanted = tag == N_ID || tag == N_START || tag == N_LENGTH || tag == N_STYLE || tag == N_DELETED;
            const uint8_t *p = ok && wanted && len <= STEP ? look_at(w, at, len) : NULL;
            const cart_rd_t v = cart_rd_init(p, p ? len : 0u);
            if (wanted && !p) ok = false;
            else if (tag == N_ID) ok = ok && len == 16u;
            else if (tag == N_START) ok = rdr_anchor_decode(v, &start);
            else if (tag == N_LENGTH) m->length = number(v, 4u, &ok);
            else if (tag == N_STYLE) m->style = (uint8_t)number(v, 1u, &ok);
            else if (tag == N_DELETED && number(v, 1u, &ok) == 1u) m->flags |= RDR_MARK_DEAD;
            else if (tag == N_NOTE && len != 0u) m->flags |= RDR_MARK_NOTE;
        }
        at += len;
    }
    const uint32_t must = 1u << N_ID | 1u << N_START | 1u << N_LENGTH;
    if (!ok || (seen & must) != must || (m->length != 0u ? (seen & 1u << N_EXACT) == 0u : start.quote_len == 0u)) {
        m->flags |= RDR_MARK_DEAD;
    }
    if ((m->flags & RDR_MARK_DEAD) != 0u) return;
    if (m->style > CART_READER_REVERSE) m->style = CART_READER_LINE;
    m->home = m->chapter = chapter_of(w->d, &start);
    m->was = m->offset = start.offset;
    m->text_size = start.text_size;
    m->text_crc = start.text_crc;
}

static cart_err_t read_all(rdr_doc_t *d, window_t *w)
{
    rdr_marks_t *m = &d->marks;
    const ikb_alloc_t alloc = {.alloc = rdr_budget_alloc, .free = rdr_budget_free, .ctx = &d->budget};
    cart_iku_t h = {.book = m->book};
    const uint8_t *head = look_at(w, 0u, CART_IKU_HEAD);
    if (!head) return w->err != CART_OK ? w->err : CART_ERR_NOT_FOUND;
    const cart_err_t err = cart_iku_decode(head, KIND, w->size, &h);
    if (err != CART_OK) return err;
    uint32_t crc = 0u;
    for (uint32_t at = CART_IKU_HEAD; at < w->size;) {
        const uint32_t n = w->size - at < STEP ? w->size - at : STEP;
        const uint8_t *p = look_at(w, at, n);
        if (!p) return w->err;
        crc = ikb_crc32_update(crc, p, n);
        at += n;
    }
    if (crc != h.crc) return CART_ERR_NOT_FOUND;
    uint32_t at = CART_IKU_HEAD;
    for (uint32_t i = 0u; i < h.records; ++i) {
        const uint8_t *p = look_at(w, at, 4u);
        if (!p) return w->err != CART_OK ? w->err : CART_ERR_NOT_FOUND;
        cart_rd_t r = cart_rd_init(p, 4u);
        const uint32_t size = cart_rd_u32(&r);
        if (size > w->size - at - 4u) return CART_ERR_NOT_FOUND;
        if (!rdr_grow(&alloc, (void **)&m->mark, sizeof(m->mark[0]), m->count, &m->cap)) return no_room(d);
        rdr_mark_t *to = &m->mark[m->count++];
        *to = (rdr_mark_t){.at = at, .size = size + 4u};
        read_mark(w, to);
        if (w->err != CART_OK) return w->err;
        at += size + 4u;
    }
    return at == w->size ? CART_OK : CART_ERR_NOT_FOUND;
}

void rdr_marks_free(rdr_doc_t *d)
{
    give(d, d->marks.mark);
    d->marks.mark = NULL;
    d->marks.count = d->marks.cap = 0u;
}

void rdr_marks_load(rdr_doc_t *d)
{
    rdr_marks_t *m = &d->marks;
    char path[RDR_USER_PATH];
    uint64_t size = 0u;
    window_t w = {.d = d};
    if (m->book == 0u) return;
    m->err = d->files.open(d->files.ctx, path, rdr_user_path(m->book, ENDING, path), &w.file, &size);
    if (m->err == CART_ERR_NOT_FOUND) m->err = CART_OK;
    else if (m->err == CART_OK) {
        w.size = size < UINT32_MAX / 2u ? (uint32_t)size : 0u;
        w.buf = (uint8_t *)take(d, STEP);
        m->err = w.buf ? read_all(d, &w) : no_room(d);
        give(d, w.buf);
        d->files.close(d->files.ctx, w.file);
        m->file_size = w.size;
        m->damaged = m->err == CART_ERR_NOT_FOUND;
        if (m->damaged) m->err = CART_OK;
        if (m->damaged || m->err != CART_OK) {
            rdr_marks_free(d);
            m->file_size = 0u;
        }
    }
}

/* A whole record without its size. NULL with *err set. */
static uint8_t *read_record(rdr_doc_t *d, const rdr_mark_t *k, cart_err_t *err)
{
    char path[RDR_USER_PATH];
    void *file = NULL;
    uint64_t size = 0u;
    uint8_t *buf = (uint8_t *)take(d, k->size); /* never 0 bytes */
    if (!buf) {
        *err = no_room(d);
        return NULL;
    }
    *err = d->files.open(d->files.ctx, path, rdr_user_path(d->marks.book, ENDING, path), &file, &size);
    if (*err == CART_OK) {
        *err = size == d->marks.file_size ? d->files.read_at(d->files.ctx, file, k->at + 4u, buf, k->size - 4u) : CART_ERR_IO;
        d->files.close(d->files.ctx, file);
    }
    if (*err == CART_OK) return buf;
    give(d, buf);
    return NULL;
}

/* The first field with this tag, empty if there is none. */
static cart_rd_t field(const uint8_t *record, uint32_t len, uint32_t wanted)
{
    cart_rd_t r = cart_rd_init(record, len), v;
    uint32_t tag;
    while (cart_iku_field(&r, &tag, &v)) {
        if (tag == wanted) return v;
    }
    return cart_rd_init(NULL, 0u);
}

/* ---- Finding marks again ---- */

static bool same_at(const rdr_text_t *t, uint32_t at, cart_rd_t v)
{
    return at <= t->size && v.len <= t->size - at && (v.len == 0u || memcmp(t->text + at, v.buf, v.len) == 0);
}

/* The copy between the same words, or else the one nearest to where it was. */
static bool find_text(const uint8_t *rec, uint32_t rec_len, uint32_t length, const rdr_text_t *t, uint32_t near,
                      uint32_t *out)
{
    const cart_rd_t exact = field(rec, rec_len, N_EXACT), tail = field(rec, rec_len, N_TAIL);
    const cart_rd_t before = field(rec, rec_len, N_PREFIX), after = field(rec, rec_len, N_SUFFIX);
    bool whole = true;
    const uint32_t crc = tail.len != 0u ? number(field(rec, rec_len, N_CRC), 4u, &whole) : 0u;
    if (exact.len == 0u || !whole || tail.len > length || (tail.len == 0u && exact.len != length)) return false;
    bool found = false, best_fits = false;
    uint32_t best = 0u;
    for (uint32_t i = 0u; length <= t->size && i <= t->size - length; ++i) {
        const char *p = (const char *)memchr(t->text + i, exact.buf[0], t->size - length - i + 1u);
        if (!p) break;
        i = (uint32_t)(p - t->text);
        if (!same_at(t, i, exact)) continue;
        if (tail.len != 0u && (!same_at(t, i + length - (uint32_t)tail.len, tail) || ikb_crc32(p, length) != crc)) continue;
        const bool fits = before.len <= i && same_at(t, i - (uint32_t)before.len, before) && same_at(t, i + length, after);
        const uint32_t away = i > near ? i - near : near - i;
        if (found && (fits == best_fits ? away >= best : best_fits)) continue;
        found = true;
        best_fits = fits;
        best = away;
        *out = i;
    }
    return found;
}

static bool on_character(const rdr_text_t *t, uint32_t at)
{
    return at == t->size || ((uint8_t)t->text[at] & 0xC0u) != 0x80u;
}

/* *known says whether the answer is one: reading may have failed. */
static bool find_mark(rdr_doc_t *d, const rdr_mark_t *k, const rdr_text_t *t, uint32_t near, uint32_t *out, bool *known)
{
    cart_err_t err = CART_OK;
    uint8_t *rec = read_record(d, k, &err);
    const uint32_t len = k->size - 4u;
    *known = rec != NULL;
    if (!rec) return false;
    bool found = false;
    if (k->length != 0u) {
        found = (t->chapter == k->home || k->length >= ACROSS_MIN) && find_text(rec, len, k->length, t, near, out);
    } else {
        rdr_anchor_t a = {0};
        found = rdr_anchor_decode(field(rec, len, N_START), &a) && (t->chapter == k->home || a.quote_len >= ACROSS_MIN) &&
                rdr_anchor_find(&a, t->text, t->size, near, out);
    }
    give(d, rec);
    return found;
}

static void settle_one(rdr_doc_t *d, rdr_mark_t *k, const rdr_text_t *t)
{
    const uint8_t bit = (uint8_t)(1u << (t->chapter + 2u - k->home));
    const bool home = t->chapter == k->home;
    if ((k->tried & bit) != 0u) return;
    if (!home && (!d->marks.moved || (k->flags & RDR_MARK_PLACED) != 0u)) return;
    uint32_t at = k->was;
    bool known = true;
    const bool same = home && t->size == k->text_size && t->crc == k->text_crc && at <= t->size &&
                      k->length <= t->size - at && on_character(t, at) && on_character(t, at + k->length);
    const uint32_t near = home ? k->was : t->chapter < k->home ? UINT32_MAX : 0u;
    const bool found = same || find_mark(d, k, t, near, &at, &known);
    if (!known) return;
    k->tried |= bit;
    if (!found) return;
    k->chapter = t->chapter;
    k->offset = at;
    k->flags = (uint8_t)((k->flags & ~(uint32_t)RDR_MARK_AWAY) | RDR_MARK_PLACED | (home ? 0u : (uint32_t)RDR_MARK_AWAY));
}

void rdr_marks_settle(rdr_doc_t *d, const rdr_text_t *t)
{
    rdr_marks_t *m = &d->marks;
    for (uint32_t i = 0u; i < m->count; ++i) {
        const rdr_mark_t *k = &m->mark[i];
        if ((k->flags & RDR_MARK_DEAD) != 0u || k->home != t->chapter) continue;
        m->moved = m->moved || t->size != k->text_size || t->crc != k->text_crc;
    }
    for (uint32_t i = 0u; i < m->count; ++i) {
        rdr_mark_t *k = &m->mark[i];
        const bool near = k->home <= t->chapter + 2u && t->chapter <= k->home + 2u;
        if ((k->flags & RDR_MARK_DEAD) == 0u && near) settle_one(d, k, t);
    }
}

/* ---- Writing ---- */

static void edit(rdr_marks_t *m, uint32_t tag, const void *data, size_t len)
{
    m->edit[m->edits++] = (rdr_field_t){.tag = (uint16_t)tag, .len = (uint16_t)len, .data = (const uint8_t *)data};
}

static void edit_drop(rdr_marks_t *m, uint32_t tag)
{
    m->edit[m->edits++] = (rdr_field_t){.tag = (uint16_t)tag, .drop = true};
}

static void edit_number(rdr_marks_t *m, uint32_t tag, uint64_t v, uint32_t bytes)
{
    uint8_t *to = m->num + m->nums;
    m->nums += bytes;
    for (uint32_t i = 0u; i < bytes; ++i) to[i] = (uint8_t)(v >> 8u * i);
    edit(m, tag, to, bytes);
}

static void put_field(cart_wr_t *w, uint32_t tag, const uint8_t *data, size_t len)
{
    cart_wr_u16(w, (uint16_t)tag);
    cart_wr_u16(w, (uint16_t)len);
    cart_wr_bytes(w, data, len);
}

/* The old record with the edits, both in the order of their tags. */
static void merge(const rdr_marks_t *m, const uint8_t *old, uint32_t old_len, cart_wr_t *w)
{
    cart_rd_t r = cart_rd_init(old, old_len), v;
    uint32_t tag, next = 0u;
    while (cart_iku_field(&r, &tag, &v)) {
        for (; next < m->edits && m->edit[next].tag <= tag; ++next) {
            const rdr_field_t *e = &m->edit[next];
            if (!e->drop) put_field(w, e->tag, e->data, e->len);
        }
        bool replaced = false;
        for (uint32_t i = 0u; i < m->edits; ++i) replaced = replaced || m->edit[i].tag == tag;
        if (!replaced) put_field(w, tag, v.buf, v.len);
    }
    for (; next < m->edits; ++next) {
        const rdr_field_t *e = &m->edit[next];
        if (!e->drop) put_field(w, e->tag, e->data, e->len);
    }
}

typedef struct {
    rdr_doc_t *d;
    void      *from, *to;
    uint8_t   *buf;
    uint32_t   at; /* in the new file */
    uint32_t   crc;
    cart_err_t err;
} copy_t;

static void append(copy_t *c, const uint8_t *data, uint32_t n)
{
    if (c->err != CART_OK || n == 0u) return;
    c->err = c->d->store.write_at(c->d->store.ctx, c->to, c->at, data, n);
    c->crc = ikb_crc32_update(c->crc, data, n);
    c->at += n;
}

static void append_old(copy_t *c, uint32_t at, uint32_t end)
{
    while (c->err == CART_OK && at < end) {
        const uint32_t n = end - at < STEP ? end - at : STEP;
        c->err = c->d->files.read_at(c->d->files.ctx, c->from, at, c->buf, n);
        if (c->err == CART_OK) append(c, c->buf, n);
        at += n;
    }
}

/* Under another name, for whoever can still make something of it. */
static cart_err_t put_aside(rdr_doc_t *d)
{
    char path[RDR_USER_PATH + 4u]; /* .ikn.bad */
    uint64_t size = 0u;
    copy_t c = {.d = d};
    const size_t len = rdr_user_path(d->marks.book, ENDING, path);
    cart_err_t err = d->files.open(d->files.ctx, path, len, &c.from, &size);
    if (err == CART_ERR_NOT_FOUND) return CART_OK;
    if (err != CART_OK) return err;
    char work[RDR_USER_PATH];
    c.buf = (uint8_t *)take(d, STEP);
    err = c.buf ? d->store.create(d->store.ctx, work, rdr_user_path(d->marks.book, ".new", work), &c.to) : no_room(d);
    if (err == CART_OK) {
        append_old(&c, 0u, size < UINT32_MAX ? (uint32_t)size : UINT32_MAX);
        memcpy(path + len, ".bad", 5u);
        err = d->store.finish(d->store.ctx, c.to, c.err == CART_OK ? path : NULL, c.err == CART_OK ? len + 4u : 0u);
        if (c.err != CART_OK) err = c.err;
    }
    give(d, c.buf);
    d->files.close(d->files.ctx, c.from);
    return err;
}

/* The file with record i, or one more, as rec has it. */
static cart_err_t write_file(rdr_doc_t *d, uint32_t i, const uint8_t *rec, uint32_t len)
{
    rdr_marks_t *m = &d->marks;
    const bool old = m->file_size != 0u;
    const uint32_t at = i < m->count ? m->mark[i].at : old ? m->file_size : CART_IKU_HEAD;
    const uint32_t behind = i < m->count ? at + m->mark[i].size : at;
    char path[RDR_USER_PATH];
    uint64_t size = 0u;
    copy_t c = {.d = d, .at = CART_IKU_HEAD};
    c.buf = (uint8_t *)take(d, STEP);
    cart_err_t err = c.buf ? CART_OK : no_room(d);
    if (err == CART_OK && old) {
        err = d->files.open(d->files.ctx, path, rdr_user_path(m->book, ENDING, path), &c.from, &size);
        if (err == CART_OK && size != m->file_size) err = CART_ERR_IO; /* not the one that was read */
    }
    if (err == CART_OK) err = d->store.create(d->store.ctx, path, rdr_user_path(m->book, ".new", path), &c.to);
    if (err == CART_OK) {
        if (old) append_old(&c, CART_IKU_HEAD, at);
        append(&c, rec, len);
        if (old) append_old(&c, behind, m->file_size);
        const cart_iku_t h = {
            .records = m->count + (i < m->count ? 0u : 1u), .body = c.at - CART_IKU_HEAD, .crc = c.crc, .book = m->book
        };
        uint8_t head[CART_IKU_HEAD];
        cart_iku_encode(head, KIND, &h);
        if (c.err == CART_OK) c.err = d->store.write_at(d->store.ctx, c.to, 0u, head, sizeof(head));
    }
    if (c.from) d->files.close(d->files.ctx, c.from);
    give(d, c.buf);
    if (err != CART_OK) return err;
    const size_t n = rdr_user_path(m->book, ENDING, path);
    err = d->store.finish(d->store.ctx, c.to, c.err == CART_OK ? path : NULL, c.err == CART_OK ? n : 0u);
    return c.err != CART_OK ? c.err : err;
}

static cart_err_t can_write(const rdr_doc_t *d, const rdr_writer_t *by)
{
    if (d->marks.book == 0u || !by->random) return CART_ERR_DENIED;
    return d->marks.err;
}

static void begin_edit(rdr_marks_t *m) { m->edits = m->nums = 0u; }

/* Carries out the edits, on record i or as a new one. */
static cart_err_t commit(rdr_doc_t *d, const rdr_writer_t *by, uint32_t i, bool gone)
{
    static const uint8_t nobody[sizeof(by->device)] = {0};
    rdr_marks_t *m = &d->marks;
    const bool fresh = i == m->count;
    const uint32_t old_len = fresh ? 0u : m->mark[i].size - 4u;
    cart_err_t err = CART_OK;
    uint8_t *old = fresh ? NULL : read_record(d, &m->mark[i], &err);
    if (err != CART_OK) return err;
    bool ok = true;
    const uint32_t sequence = fresh ? 0u : number(field(old, old_len, N_SEQUENCE), 4u, &ok);
    edit_number(m, N_UPDATED, by->now, 8u);
    edit_number(m, N_SEQUENCE, sequence + 1u, 4u);
    if (memcmp(by->device, nobody, sizeof(nobody)) != 0) edit(m, N_DEVICE, by->device, sizeof(by->device));
    else edit_drop(m, N_DEVICE);
    if (gone) edit_number(m, N_DELETED, 1u, 1u);

    size_t room = 4u + old_len;
    for (uint32_t k = 0u; k < m->edits; ++k) room += 4u + (size_t)m->edit[k].len;
    uint8_t *rec = (uint8_t *)take(d, room);
    if (!rec) err = no_room(d);
    cart_wr_t w = cart_wr_init(rec, rec ? room : 0u);
    cart_wr_u32(&w, 0u);
    merge(m, old, old_len, &w);
    const uint32_t len = (uint32_t)w.len;
    cart_wr_t size = cart_wr_init(rec, rec ? 4u : 0u);
    cart_wr_u32(&size, len - 4u);
    if (err == CART_OK && w.bad) err = CART_ERR_FAULT;
    if (err == CART_OK && m->damaged) {
        err = put_aside(d);
        if (err == CART_OK) m->damaged = false;
    }
    if (err == CART_OK) err = write_file(d, i, rec, len);
    give(d, rec);
    give(d, old);
    if (err != CART_OK) return err;
    ++m->rev;
    if (fresh) {
        m->mark[i].at = m->file_size != 0u ? m->file_size : CART_IKU_HEAD;
        m->mark[i].size = len;
        ++m->count;
        m->file_size = m->mark[i].at + len;
        return CART_OK;
    }
    const uint32_t before = m->mark[i].size;
    m->mark[i].size = len;
    m->file_size = m->file_size - before + len;
    for (uint32_t k = i + 1u; k < m->count; ++k) m->mark[k].at = m->mark[k].at - before + len;
    return CART_OK;
}

/* At most max bytes of whole characters from one end of the text. */
static uint32_t head_of(const char *p, uint32_t n, uint32_t max)
{
    if (n <= max) return n;
    while (max > 0u && ((uint8_t)p[max] & 0xC0u) == 0x80u) --max;
    return max;
}
static uint32_t tail_of(const char *p, uint32_t n, uint32_t max)
{
    if (n <= max) return n;
    uint32_t from = n - max;
    while (from < n && ((uint8_t)p[from] & 0xC0u) == 0x80u) ++from;
    return n - from;
}

static void edit_start(rdr_doc_t *d, const rdr_text_t *t, uint32_t offset, bool quote)
{
    rdr_marks_t *m = &d->marks;
    const cart_reader_page_t at = {.start = {t->chapter, offset}};
    rdr_anchor_t a = {
        .uid = rdr_doc_uid(d, t->chapter), .chapter = t->chapter, .text_size = t->size, .text_crc = t->crc,
        .parts = rdr_doc_parts(d, &at)
    };
    rdr_anchor_set(&a, t->text, t->size, offset);
    if (!quote) a.quote_len = 0u;
    cart_wr_t w = cart_wr_init(m->anchor, sizeof(m->anchor));
    rdr_anchor_encode(&w, &a);
    edit(m, N_START, m->anchor, w.len);
}

static void edit_exact(rdr_marks_t *m, const rdr_text_t *t, uint32_t offset, uint32_t length)
{
    const char *p = t->text + offset;
    if (length <= EXACT_MAX) {
        edit(m, N_EXACT, p, length);
        return;
    }
    const uint32_t tail = tail_of(p, length, ENDS_MAX);
    edit(m, N_EXACT, p, head_of(p, length, ENDS_MAX));
    edit(m, N_TAIL, p + length - tail, tail);
    edit_number(m, N_CRC, ikb_crc32(p, length), 4u);
}

cart_err_t rdr_marks_add(rdr_doc_t *d, const rdr_writer_t *by, const rdr_text_t *t, uint32_t offset, uint32_t length,
                         const cart_reader_mark_req_t *q, uint32_t *out_mark)
{
    rdr_marks_t *m = &d->marks;
    const ikb_alloc_t alloc = {.alloc = rdr_budget_alloc, .free = rdr_budget_free, .ctx = &d->budget};
    cart_err_t err = can_write(d, by);
    if (err != CART_OK) return err;
    if (offset > t->size || length > t->size - offset || (length == 0u && offset == t->size)) return CART_ERR_INVALID;
    if (!rdr_grow(&alloc, (void **)&m->mark, sizeof(m->mark[0]), m->count, &m->cap)) return no_room(d);
    uint8_t id[16];
    by->random(id, sizeof(id));
    begin_edit(m);
    edit(m, N_ID, id, sizeof(id));
    edit_start(d, t, offset, length == 0u);
    edit_number(m, N_LENGTH, length, 4u);
    if (length != 0u) {
        const char *behind = t->text + offset + length;
        const uint32_t before = tail_of(t->text, offset, AROUND_MAX);
        edit_exact(m, t, offset, length);
        edit(m, N_PREFIX, t->text + offset - before, before);
        edit(m, N_SUFFIX, behind, head_of(behind, t->size - offset - length, AROUND_MAX));
        edit_number(m, N_STYLE, q->style, 1u);
    }
    const bool note = q->note_len != CART_READER_KEEP && q->note_len != 0u;
    if (note) edit(m, N_NOTE, q->note, q->note_len);
    edit_number(m, N_CREATED, by->now, 8u);
    m->mark[m->count] = (rdr_mark_t){
        .chapter = t->chapter, .offset = offset, .length = length, .home = t->chapter, .was = offset,
        .text_size = t->size, .text_crc = t->crc, .style = (uint8_t)(length != 0u ? q->style : 0u),
        .flags = (uint8_t)(RDR_MARK_PLACED | (note ? RDR_MARK_NOTE : 0u)), .tried = 1u << 2
    };
    err = commit(d, by, m->count, false);
    if (err == CART_OK) *out_mark = m->count; /* numbers start at 1 */
    return err;
}

static rdr_mark_t *mark_of(rdr_doc_t *d, uint32_t mark)
{
    rdr_marks_t *m = &d->marks;
    if (mark == 0u || mark > m->count || (m->mark[mark - 1u].flags & RDR_MARK_DEAD) != 0u) return NULL;
    return &m->mark[mark - 1u];
}

cart_err_t rdr_marks_change(rdr_doc_t *d, const rdr_writer_t *by, const cart_reader_mark_req_t *q)
{
    cart_err_t err = can_write(d, by);
    if (err != CART_OK) return err;
    rdr_mark_t *k = mark_of(d, q->mark);
    if (!k) return CART_ERR_NOT_FOUND;
    begin_edit(&d->marks);
    const bool style = q->style != CART_READER_KEEP && k->length != 0u, note = q->note_len != CART_READER_KEEP;
    if (style) edit_number(&d->marks, N_STYLE, q->style, 1u);
    if (note && q->note_len != 0u) edit(&d->marks, N_NOTE, q->note, q->note_len);
    else if (note) edit_drop(&d->marks, N_NOTE);
    if (d->marks.edits == 0u) return CART_OK;
    err = commit(d, by, q->mark - 1u, false);
    if (err != CART_OK) return err;
    if (style) k->style = (uint8_t)q->style;
    if (note) k->flags = (uint8_t)((k->flags & ~(uint32_t)RDR_MARK_NOTE) | (q->note_len != 0u ? (uint32_t)RDR_MARK_NOTE : 0u));
    return CART_OK;
}

cart_err_t rdr_marks_remove(rdr_doc_t *d, const rdr_writer_t *by, uint32_t mark)
{
    cart_err_t err = can_write(d, by);
    if (err != CART_OK) return err;
    rdr_mark_t *k = mark_of(d, mark);
    if (!k) return CART_ERR_NOT_FOUND;
    begin_edit(&d->marks);
    for (uint32_t tag = N_START; tag <= N_CREATED; ++tag) edit_drop(&d->marks, tag);
    err = commit(d, by, mark - 1u, true);
    if (err == CART_OK) k->flags = RDR_MARK_DEAD;
    return err;
}

/* ---- Telling ---- */

static bool before(const rdr_mark_t *a, const rdr_mark_t *b)
{
    if (a->chapter != b->chapter) return a->chapter < b->chapter;
    return a->offset != b->offset ? a->offset < b->offset : a->at < b->at;
}

/* The marks that live in the order of the book. */
static uint32_t sorted(const rdr_marks_t *m, uint32_t *order)
{
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < m->count; ++i) {
        if ((m->mark[i].flags & RDR_MARK_DEAD) == 0u) order[n++] = i;
    }
    for (uint32_t gap = n / 2u; gap != 0u; gap = gap == 2u ? 1u : gap * 5u / 11u) {
        for (uint32_t i = gap; i < n; ++i) {
            const uint32_t one = order[i];
            uint32_t k = i;
            for (; k >= gap && before(&m->mark[one], &m->mark[order[k - gap]]); k -= gap) order[k] = order[k - gap];
            order[k] = one;
        }
    }
    return n;
}

/* One line, in whole characters. */
static void excerpt(char out[CART_READER_EXCERPT_MAX], cart_rd_t v)
{
    const uint32_t n = head_of((const char *)v.buf, (uint32_t)v.len, CART_READER_EXCERPT_MAX - 1u);
    if (n == 0u || !cart_utf8_valid(v.buf, n)) return;
    memcpy(out, v.buf, n);
    for (uint32_t i = 0u; i < n; ++i) {
        if ((uint8_t)out[i] < ' ') out[i] = ' ';
    }
}

static cart_err_t tell(rdr_doc_t *d, uint32_t i, cart_wr_t *w)
{
    const rdr_mark_t *k = &d->marks.mark[i];
    cart_err_t err = CART_OK;
    uint8_t *rec = read_record(d, k, &err);
    if (!rec) return err;
    const uint32_t len = k->size - 4u;
    const bool lost = (k->flags & RDR_MARK_PLACED) == 0u && (k->tried & 1u << 2) != 0u;
    cart_reader_mark_t e = {
        .at = {k->chapter, k->offset}, .length = k->length, .mark = i + 1u, .style = k->style,
        .flags = (uint16_t)((k->length == 0u ? (uint32_t)CART_READER_MARK_BOOKMARK : 0u) |
                            ((k->flags & RDR_MARK_NOTE) != 0u ? (uint32_t)CART_READER_MARK_NOTE : 0u) |
                            (lost ? (uint32_t)CART_READER_MARK_LOST : 0u))
    };
    if (k->length != 0u) {
        excerpt(e.text, field(rec, len, N_EXACT));
    } else {
        rdr_anchor_t a = {0};
        if (rdr_anchor_decode(field(rec, len, N_START), &a)) {
            excerpt(e.text, cart_rd_init((const uint8_t *)a.quote, a.quote_len));
        }
    }
    excerpt(e.note, field(rec, len, N_NOTE));
    give(d, rec);
    cart_reader_mark_encode(w, &e);
    return CART_OK;
}

cart_err_t rdr_marks_list(rdr_doc_t *d, const cart_reader_toc_req_t *q, cart_wr_t *entries, cart_reader_marks_head_t *head)
{
    const rdr_marks_t *m = &d->marks;
    *head = (cart_reader_marks_head_t){.next_offset = q->offset, .end = true};
    if (m->err != CART_OK) return m->err;
    if (m->count == 0u) return CART_OK;
    uint32_t *order = (uint32_t *)take(d, m->count * sizeof(order[0]));
    if (!order) return no_room(d);
    cart_err_t err = CART_OK;
    head->total = sorted(m, order);
    while (err == CART_OK && head->next_offset < head->total && head->count < q->limit) {
        err = tell(d, order[head->next_offset], entries);
        ++head->next_offset;
        ++head->count;
    }
    head->end = head->next_offset >= head->total;
    give(d, order);
    return err;
}

cart_err_t rdr_marks_note(rdr_doc_t *d, uint32_t mark, uint8_t *data, size_t cap, size_t *len)
{
    const rdr_mark_t *k = mark_of(d, mark);
    *len = 0u;
    if (!k) return CART_ERR_NOT_FOUND;
    if ((k->flags & RDR_MARK_NOTE) == 0u) return CART_OK;
    cart_err_t err = CART_OK;
    uint8_t *rec = read_record(d, k, &err);
    if (!rec) return err;
    const cart_rd_t v = field(rec, k->size - 4u, N_NOTE);
    *len = v.len;
    if (data && v.len <= cap) memcpy(data, v.buf, v.len);
    give(d, rec);
    return data && *len > cap ? CART_ERR_OVERFLOW : CART_OK;
}
