#include "wk_priv.h"

#include "cart_iku.h"
#include "ikb/ikb_codec.h"

#include <string.h>

/* The .ikt of InkBook, docs/companion-formats.md there, section 8: one for each
 * chapter, beside its .ikc. First the chapter, then the ranges, then thoughts and
 * replies in the order they came. */
enum { T_CHAPTER = 1, T_RANGE = 2, T_THOUGHT = 3, T_REPLY = 4 };
enum {
    F_TYPE = 1, F_UID = 2, F_SIZE = 3, F_CRC = 4, F_FETCHED = 5, F_SYNC = 6, F_START = 7, F_END = 8, F_OFFSET = 9,
    F_LENGTH = 10, F_PLACE = 11, F_PEOPLE = 12, F_TOTAL = 13, F_NEXT = 14, F_THOUGHT = 15, F_REPLY = 16, F_NAME = 18,
    F_CREATED = 19, F_LIKES = 20, F_TEXT = 21, F_QUOTE = 22, F_TO_NAME = 24
};

#define FILE_MAX   (2u * 1024u * 1024u)
#define BODY_MAX   (256u * 1024u) /* in memory */
#define CHAPTER_REC 64u
#define RANGE_REC  160u /* at most */
#define HEADS      160u /* of a thought, around its strings */

bool wk_grow(const cart_sys_hal_t *sys, void **p, uint32_t *cap, uint32_t need, size_t each)
{
    if (need <= *cap) return true;
    uint32_t n = *cap < 16u ? 16u : *cap;
    while (n < need) n += n / 2u;
    void *q = sys->alloc_fn(sys->ctx, (size_t)n * each);
    if (!q) return false;
    if (*p) {
        memcpy(q, *p, (size_t)*cap * each);
        sys->free_fn(sys->ctx, *p);
    }
    *p = q;
    *cap = n;
    return true;
}

/* ---- Writing ---- */

static void put_tag(cart_wr_t *w, uint32_t tag, size_t len)
{
    cart_wr_u16(w, (uint16_t)tag);
    cart_wr_u16(w, (uint16_t)len);
}

static void put8(cart_wr_t *w, uint32_t tag, uint32_t v)
{
    put_tag(w, tag, 1u);
    cart_wr_u8(w, (uint8_t)v);
}

static void put32(cart_wr_t *w, uint32_t tag, uint32_t v)
{
    put_tag(w, tag, 4u);
    cart_wr_u32(w, v);
}

static void put64(cart_wr_t *w, uint32_t tag, uint64_t v)
{
    put_tag(w, tag, 8u);
    cart_iku_u64(w, v);
}

static void put_text(cart_wr_t *w, uint32_t tag, const char *s, size_t len)
{
    put_tag(w, tag, len);
    cart_wr_bytes(w, s, len);
}

static size_t record_begin(cart_wr_t *w)
{
    const size_t at = w->len;
    cart_wr_u32(w, 0u);
    return at;
}

static void record_end(cart_wr_t *w, size_t at)
{
    if (w->bad) return;
    cart_wr_t size = cart_wr_init(w->buf + at, 4u);
    cart_wr_u32(&size, (uint32_t)(w->len - at - 4u));
}

static size_t number(char out[20], uint64_t v)
{
    char back[20];
    size_t n = 0u;
    do back[n++] = (char)('0' + (char)(v % 10u)); while ((v /= 10u) != 0u);
    for (size_t i = 0u; i < n; ++i) out[i] = back[n - 1u - i];
    return n;
}

static void put_range(cart_wr_t *w, uint32_t uid, const wk_range_t *r)
{
    const size_t at = record_begin(w);
    char sync[20];
    put8(w, F_TYPE, T_RANGE);
    put32(w, F_UID, uid);
    if (r->fetched != 0u) put64(w, F_FETCHED, r->fetched);
    if (r->sync != 0u) put_text(w, F_SYNC, sync, number(sync, r->sync));
    put32(w, F_START, (uint32_t)r->start);
    put32(w, F_END, (uint32_t)r->end);
    if (r->place != 0u) {
        put32(w, F_OFFSET, r->from);
        put32(w, F_LENGTH, r->length);
    }
    put8(w, F_PLACE, r->place);
    put32(w, F_PEOPLE, r->people);
    if (r->fetched != 0u) put32(w, F_TOTAL, r->total);
    if (r->next != 0u) put32(w, F_NEXT, r->next);
    record_end(w, at);
}

static void put_record(cart_wr_t *w, uint32_t uid, const wk_record_t *r)
{
    const size_t at = record_begin(w);
    put8(w, F_TYPE, r->type);
    if (r->type == T_THOUGHT) {
        put32(w, F_UID, uid);
        put32(w, F_START, (uint32_t)r->start);
        put32(w, F_END, (uint32_t)r->end);
        if (r->fetched != 0u) put64(w, F_FETCHED, r->fetched);
        put32(w, F_TOTAL, r->total);
        if (r->next != 0u) put32(w, F_NEXT, r->next);
    }
    put_text(w, F_THOUGHT, r->id, r->id_len);
    if (r->type == T_REPLY) put_text(w, F_REPLY, r->reply, r->reply_len);
    put_text(w, F_NAME, r->author, r->author_len);
    if (r->created != 0u) put64(w, F_CREATED, r->created);
    put32(w, F_LIKES, r->likes);
    put_text(w, F_TEXT, r->text, r->text_len);
    if (r->quote_len != 0u) put_text(w, F_QUOTE, r->quote, r->quote_len);
    if (r->to_len != 0u) put_text(w, F_TO_NAME, r->to, r->to_len);
    record_end(w, at);
}

static uint32_t room_for(const wk_record_t *r)
{
    return HEADS + (uint32_t)r->id_len + r->reply_len + r->author_len + r->to_len + r->text_len + r->quote_len;
}

/* ---- Records in memory ---- */

void wk_notes_clear(wk_notes_t *n)
{
    n->sys->free_fn(n->sys->ctx, n->range);
    n->sys->free_fn(n->sys->ctx, n->body);
    *n = (wk_notes_t){.sys = n->sys};
}

static uint64_t rd64(cart_rd_t *r)
{
    const uint64_t low = cart_rd_u32(r);
    return low | (uint64_t)cart_rd_u32(r) << 32;
}

static void take_text(cart_rd_t *v, const char **s, uint16_t *len)
{
    *len = (uint16_t)v->len;
    *s = (const char *)cart_rd_take(v, v->len);
    if (*len != 0u && !cart_utf8_valid((const uint8_t *)*s, *len)) v->bad = true;
}

static bool read_record(cart_rd_t r, wk_record_t *out)
{
    cart_rd_t v;
    uint32_t tag, seen = 0u;
    while (cart_iku_field(&r, &tag, &v)) {
        if (tag == 0u || tag > F_TO_NAME || (seen & 1u << tag) != 0u) continue;
        seen |= 1u << tag;
        switch (tag) {
        case F_TYPE:    out->type = cart_rd_u8(&v); break;
        case F_START:   out->start = cart_rd_i32(&v); break;
        case F_END:     out->end = cart_rd_i32(&v); break;
        case F_FETCHED: out->fetched = rd64(&v); break;
        case F_CREATED: out->created = rd64(&v); break;
        case F_TOTAL:   out->total = cart_rd_u32(&v); break;
        case F_NEXT:    out->next = cart_rd_u32(&v); break;
        case F_LIKES:   out->likes = cart_rd_u32(&v); break;
        case F_THOUGHT: take_text(&v, &out->id, &out->id_len); break;
        case F_REPLY:   take_text(&v, &out->reply, &out->reply_len); break;
        case F_NAME:    take_text(&v, &out->author, &out->author_len); break;
        case F_TO_NAME: take_text(&v, &out->to, &out->to_len); break;
        case F_TEXT:    take_text(&v, &out->text, &out->text_len); break;
        case F_QUOTE:   take_text(&v, &out->quote, &out->quote_len); break;
        default: continue;
        }
        if (!cart_rd_done(&v)) return false;
    }
    const uint32_t both = 1u << F_TYPE | 1u << F_THOUGHT | 1u << F_NAME | 1u << F_TEXT;
    return !r.bad && (seen & both) == both && out->id_len != 0u &&
           (out->type == T_REPLY || (out->type == T_THOUGHT && (seen & (1u << F_START | 1u << F_END)) ==
                                                                   (1u << F_START | 1u << F_END)));
}

bool wk_notes_next(const wk_notes_t *n, uint32_t *at, wk_record_t *out)
{
    while (*at < n->len) {
        cart_rd_t r = cart_rd_init(n->body + *at, n->len - *at);
        const uint32_t size = cart_rd_u32(&r);
        const uint8_t *p = cart_rd_take(&r, size);
        if (!p) return false;
        *out = (wk_record_t){.at = *at, .bytes = size + 4u};
        *at += size + 4u;
        if (read_record(cart_rd_init(p, size), out)) return true;
    }
    return false;
}

bool wk_notes_add(wk_notes_t *n, const wk_record_t *r)
{
    const uint32_t most = n->len + room_for(r);
    if (most > BODY_MAX) return false;
    void *body = n->body;
    if (!wk_grow(n->sys, &body, &n->body_cap, most, 1u)) return false;
    n->body = (uint8_t *)body;
    cart_wr_t w = cart_wr_init(n->body + n->len, n->body_cap - n->len);
    put_record(&w, n->book->ch[n->chapter].uid, r);
    if (w.bad) return false;
    n->len += (uint32_t)w.len;
    return true;
}

bool wk_notes_replace(wk_notes_t *n, uint32_t at, const wk_record_t *r)
{
    cart_rd_t old = cart_rd_init(n->body + at, n->len - at);
    const uint32_t was = cart_rd_u32(&old) + 4u, most = n->len + room_for(r);
    uint8_t *to = (uint8_t *)n->sys->alloc_fn(n->sys->ctx, most);
    if (!to) return false;
    cart_wr_t w = cart_wr_init(to, most);
    cart_wr_bytes(&w, n->body, at);
    put_record(&w, n->book->ch[n->chapter].uid, r);
    cart_wr_bytes(&w, n->body + at + was, n->len - at - was);
    if (w.bad) {
        n->sys->free_fn(n->sys->ctx, to);
        return false;
    }
    n->sys->free_fn(n->sys->ctx, n->body);
    n->body = to;
    n->body_cap = most;
    n->len = (uint32_t)w.len;
    return true;
}

static void cut(wk_notes_t *n, const wk_record_t *r)
{
    memmove(n->body + r->at, n->body + r->at + r->bytes, n->len - r->at - r->bytes);
    n->len -= r->bytes;
}

static bool same_text(const char *a, size_t an, const char *b, size_t bn) { return an == bn && memcmp(a, b, an) == 0; }

void wk_notes_drop_replies(wk_notes_t *n, const char *id, uint16_t id_len, uint32_t end)
{
    char key[WR_MAX_REVIEW_ID_LEN];
    wk_record_t r;
    if (id_len > sizeof(key)) return;
    memcpy(key, id, id_len); /* it moves */
    for (uint32_t at = 0u; at < end && wk_notes_next(n, &at, &r);) {
        if (r.at >= end || r.type != T_REPLY || !same_text(r.id, r.id_len, key, id_len)) continue;
        at = r.at;
        end -= r.bytes;
        cut(n, &r);
    }
}

void wk_notes_drop(wk_notes_t *n, const wk_range_t *about, uint32_t end)
{
    wk_record_t r;
    for (uint32_t at = 0u; at < end && wk_notes_next(n, &at, &r);) {
        if (r.at >= end || r.type != T_THOUGHT || r.start != about->start || r.end != about->end) continue;
        const uint32_t before = n->len;
        wk_notes_drop_replies(n, r.id, r.id_len, end);
        end -= before - n->len;
        /* Its own place may be another now: from the start. */
        at = 0u;
        while (wk_notes_next(n, &at, &r) && (r.type != T_THOUGHT || r.start != about->start || r.end != about->end)) {}
        end -= r.bytes;
        cut(n, &r);
        at = 0u;
    }
}

void wk_notes_trim(wk_notes_t *n, const wk_range_t *keep)
{
    wk_record_t r;
    for (uint32_t pass = 0u; pass < 2u; ++pass) {
        for (uint32_t at = 0u; n->len > BODY_MAX / 2u && wk_notes_next(n, &at, &r);) {
            if (pass == 0u ? r.type != T_REPLY : r.type != T_THOUGHT || (r.start == keep->start && r.end == keep->end)) continue;
            for (uint32_t i = 0u; i < n->ranges && pass == 1u; ++i) { /* to be asked for again */
                if (n->range[i].start == r.start && n->range[i].end == r.end) n->range[i].fetched = n->range[i].next = 0u;
            }
            at = r.at;
            cut(n, &r);
        }
    }
    /* What replies there were is no longer known. */
    for (uint32_t at = 0u; wk_notes_next(n, &at, &r);) {
        uint32_t i = 0u;
        bool any = false;
        if (r.type != T_THOUGHT || r.fetched == 0u) continue;
        for (wk_record_t k; !any && wk_notes_next(n, &i, &k);) any = k.type == T_REPLY && same_text(k.id, k.id_len, r.id, r.id_len);
        if (any) continue;
        r.fetched = r.next = 0u;
        if (!wk_notes_replace(n, r.at, &r)) return;
        at = r.at; /* shorter than it was; now it is passed over */
    }
}

/* ---- Files ---- */

static bool read_range(cart_rd_t r, uint32_t *type, wk_notes_t *n, wk_range_t *out)
{
    cart_rd_t v;
    uint32_t tag, seen = 0u;
    *type = 0u;
    while (cart_iku_field(&r, &tag, &v)) {
        if (tag == 0u || tag > F_TO_NAME || (seen & 1u << tag) != 0u) continue;
        seen |= 1u << tag;
        switch (tag) {
        case F_TYPE:    *type = cart_rd_u8(&v); break;
        case F_SIZE:    n->size = cart_rd_u32(&v); break;
        case F_CRC:     n->crc = cart_rd_u32(&v); break;
        case F_FETCHED: out->fetched = rd64(&v); break;
        case F_SYNC:
            for (; v.pos < v.len && v.pos < 19u;) {
                const uint8_t c = cart_rd_u8(&v);
                if (c < '0' || c > '9') return false;
                out->sync = out->sync * 10u + (uint64_t)(c - '0');
            }
            break;
        case F_START:   out->start = cart_rd_i32(&v); break;
        case F_END:     out->end = cart_rd_i32(&v); break;
        case F_OFFSET:  out->from = cart_rd_u32(&v); break;
        case F_LENGTH:  out->length = cart_rd_u32(&v); break;
        case F_PLACE:   out->place = cart_rd_u8(&v); break;
        case F_PEOPLE:  out->people = cart_rd_u32(&v); break;
        case F_TOTAL:   out->total = cart_rd_u32(&v); break;
        case F_NEXT:    out->next = cart_rd_u32(&v); break;
        default: continue;
        }
        if (!cart_rd_done(&v)) return false;
        if (*type >= T_THOUGHT) return true;
    }
    if (*type == T_CHAPTER) n->fetched = out->fetched;
    const uint32_t place = 1u << F_OFFSET | 1u << F_LENGTH;
    return !r.bad && (*type != T_RANGE || out->place == 0u || ((seen & place) == place && out->place <= 2u));
}

static cart_err_t take_file(wk_notes_t *n, const uint8_t *file, uint32_t size)
{
    cart_iku_t h = {.book = cart_iku_hash(0u, n->book->name, strlen(n->book->name))};
    cart_err_t err = cart_iku_decode(file, CART_IKU_THOUGHTS, size, &h);
    if (err != CART_OK) return err;
    if (ikb_crc32(file + CART_IKU_HEAD, h.body) != h.crc) return CART_ERR_NOT_FOUND;
    cart_rd_t r = cart_rd_init(file + CART_IKU_HEAD, h.body);
    while (r.pos < r.len) {
        wk_range_t one = {0};
        uint32_t type;
        const size_t at = r.pos;
        const uint32_t len = cart_rd_u32(&r);
        const uint8_t *p = cart_rd_take(&r, len);
        if (!p || !read_range(cart_rd_init(p, len), &type, n, &one)) return CART_ERR_NOT_FOUND;
        if (type >= T_THOUGHT) { /* these come last */
            n->len = (uint32_t)(r.len - at);
            if (n->len > BODY_MAX) return CART_ERR_NOT_FOUND;
            void *body = NULL;
            if (!wk_grow(n->sys, &body, &n->body_cap, n->len, 1u)) return CART_ERR_NOMEM;
            n->body = (uint8_t *)body;
            memcpy(n->body, r.buf + at, n->len);
            break;
        }
        if (type != T_RANGE || n->ranges == WK_MARKS_MAX) continue;
        void *range = n->range;
        if (!wk_grow(n->sys, &range, &n->range_cap, n->ranges + 1u, sizeof(*n->range))) return CART_ERR_NOMEM;
        n->range = (wk_range_t *)range;
        n->range[n->ranges++] = one;
    }
    return CART_OK;
}

cart_err_t wk_notes_load(wk_notes_t *n, const mod_weread_cfg_t *cfg, const wk_book_t *b, uint32_t chapter)
{
    if (n->book == b && n->chapter == chapter) return n->fetched != 0u ? CART_OK : CART_ERR_NOT_FOUND;
    wk_notes_clear(n);
    n->book = b;
    n->chapter = chapter;
    char path[CART_BOOK_PATH];
    void *f = NULL;
    uint64_t size = 0u;
    cart_err_t err = cfg->files.open(cfg->files.ctx, path, wk_chapter_path(b, chapter, "ikt", path), &f, &size);
    if (err != CART_OK) return err;
    uint8_t *file = NULL;
    if (size < CART_IKU_HEAD || size > FILE_MAX) err = CART_ERR_NOT_FOUND;
    else if (!(file = (uint8_t *)n->sys->alloc_fn(n->sys->ctx, (size_t)size))) err = CART_ERR_NOMEM;
    if (err == CART_OK) err = cfg->files.read_at(cfg->files.ctx, f, 0u, file, (size_t)size);
    cfg->files.close(cfg->files.ctx, f);
    if (err == CART_OK) err = take_file(n, file, (uint32_t)size);
    n->sys->free_fn(n->sys->ctx, file);
    if (err != CART_OK) {
        wk_notes_clear(n);
        n->book = b;
        n->chapter = chapter;
    }
    return err;
}

cart_err_t wk_notes_save(const wk_notes_t *n, const mod_weread_cfg_t *cfg)
{
    const uint32_t uid = n->book->ch[n->chapter].uid;
    const uint32_t most = CART_IKU_HEAD + CHAPTER_REC + n->ranges * RANGE_REC + n->len;
    uint8_t *file = (uint8_t *)n->sys->alloc_fn(n->sys->ctx, most);
    if (!file) return CART_ERR_NOMEM;
    cart_wr_t w = cart_wr_init(file, most);
    cart_wr_zero(&w, CART_IKU_HEAD);
    const size_t at = record_begin(&w);
    put8(&w, F_TYPE, T_CHAPTER);
    put32(&w, F_UID, uid);
    put32(&w, F_SIZE, n->size);
    put32(&w, F_CRC, n->crc);
    put64(&w, F_FETCHED, n->fetched);
    record_end(&w, at);
    for (uint32_t i = 0u; i < n->ranges; ++i) put_range(&w, uid, &n->range[i]);
    cart_wr_bytes(&w, n->body, n->len);
    cart_iku_t h = {.records = 1u + n->ranges, .book = cart_iku_hash(0u, n->book->name, strlen(n->book->name))};
    wk_record_t r;
    for (uint32_t i = 0u; wk_notes_next(n, &i, &r);) ++h.records;
    h.body = (uint32_t)(w.len - CART_IKU_HEAD);
    h.crc = ikb_crc32(file + CART_IKU_HEAD, h.body);
    cart_iku_encode(file, CART_IKU_THOUGHTS, &h);

    char path[CART_BOOK_PATH];
    void *f = NULL;
    const cart_store_api_t *s = &cfg->store;
    cart_err_t err = w.bad ? CART_ERR_FAULT : s->create(s->ctx, path, wk_chapter_path(n->book, n->chapter, "itn", path), &f);
    if (err == CART_OK) {
        err = s->write_at(s->ctx, f, 0u, file, w.len);
        const size_t len = wk_chapter_path(n->book, n->chapter, "ikt", path);
        const cart_err_t end = s->finish(s->ctx, f, err == CART_OK ? path : NULL, err == CART_OK ? len : 0u);
        if (err == CART_OK) err = end;
    }
    n->sys->free_fn(n->sys->ctx, file);
    return err;
}

/* ---- Places ---- */

/* Bytes of white space or of a picture at the front, which quotes may leave out. */
static uint32_t gap(const char *s, uint32_t n)
{
    if (n != 0u && (s[0] == ' ' || (s[0] >= '\t' && s[0] <= '\r'))) return 1u;
    if (n >= 2u && memcmp(s, "\xC2\xA0", 2u) == 0) return 2u;
    return n >= 3u && (memcmp(s, "\xE3\x80\x80", 3u) == 0 || memcmp(s, "\xEF\xBF\xBC", 3u) == 0) ? 3u : 0u;
}

/* How much of the text the quote takes that begins there, 0 if it does not. */
static uint32_t quoted(const char *text, uint32_t size, const char *quote, uint32_t len)
{
    uint32_t i = 0u, k = 0u, n, end = 0u;
    for (;;) {
        while ((n = gap(quote + k, len - k)) != 0u) k += n;
        if (k == len) return end;
        while ((n = gap(text + i, size - i)) != 0u) i += n;
        if (i == size || text[i++] != quote[k++]) return 0u;
        end = i;
    }
}

bool wk_range_check(wk_range_t *r, const char *text, uint32_t size, const char *quote, uint32_t len)
{
    const wk_range_t was = *r;
    uint32_t n;
    while ((n = gap(quote, len)) != 0u) {
        quote += n;
        len -= n;
    }
    if (len == 0u || size == 0u || r->place == 2u) return false;
    /* A quote may be shortened, so the range only has to begin with it. */
    if (r->place != 0u && r->from < size && quoted(text + r->from, size - r->from, quote, len) != 0u) {
        r->place = 2u;
        return true; /* worth writing down, though it looks the same */
    }
    uint32_t hits = 0u, at = 0u, length = 0u;
    for (uint32_t i = 0u; i < size && hits < 2u; ++i) {
        const char *p = (const char *)memchr(text + i, quote[0], size - i);
        if (!p) break;
        i = (uint32_t)(p - text);
        n = quoted(p, size - i, quote, len);
        if (n == 0u) continue;
        at = i;
        length = n;
        ++hits;
    }
    if (hits == 1u) {
        r->from = at;
        r->length = length;
        r->place = 2u;
    } else {
        r->place = 0u;
    }
    return r->place != was.place || r->from != was.from || r->length != was.length;
}
