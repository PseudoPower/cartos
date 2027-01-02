#include "rdr_priv.h"

#include "ikb/ikb_codec.h"

#include <string.h>

/* The .ikd of InkBook, docs/companion-formats.md there, sections 9 and 10. The
 * common words, their forms and the index stay in memory while a book is open
 * that wants them; an entry is read from its block when it is asked for. English
 * with Chinese meanings is what there is so far. */
#define DIR      "cartos/dict/"
#define HEAD     96u
#define ENTRY    12u     /* of COMMON and FORMS */
#define BLOCK    24u     /* of INDEX */
#define KEEP_MAX 0x800000u /* of it all in memory */
#define RAW_MAX  0x40000u
#define NONE     UINT32_MAX

enum { META = 0, COMMON, FORMS, INDEX, BLOCKS };
enum { M_FROM = 2, M_TO = 3 };
enum { E_WORD = 1, E_WRITTEN = 2, E_PHONETIC = 3, E_MEANING = 4, E_DEFINITION = 5 };

static uint32_t le16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

static void *take(const rdr_dict_t *k, size_t n) { return k->sys->alloc_fn(k->sys->ctx, n); }
static void  give(const rdr_dict_t *k, void *p) { k->sys->free_fn(k->sys->ctx, p); }

/* ---- Which file ---- */

typedef struct {
    const char *behind; /* the one before */
    char        name[RDR_DICT_NAME];
} next_t;

static bool on_name(void *to, const char *name, bool is_dir)
{
    next_t *n = (next_t *)to;
    const size_t len = strlen(name);
    if (is_dir || name[0] == '.' || len < 5u || len >= sizeof(n->name) || strcmp(name + len - 4u, ".ikd") != 0) return true;
    if (strcmp(name, n->behind) <= 0 || (n->name[0] != '\0' && strcmp(name, n->name) >= 0)) return true;
    memcpy(n->name, name, len + 1u);
    return true;
}

static cart_err_t open_named(const rdr_dict_t *k, const char *name, void **file, uint64_t *size)
{
    char path[sizeof(DIR) + RDR_DICT_NAME];
    const size_t len = strlen(name);
    memcpy(path, DIR, sizeof(DIR) - 1u);
    memcpy(path + sizeof(DIR) - 1u, name, len);
    return k->files.open(k->files.ctx, path, sizeof(DIR) - 1u + len, file, size);
}

static bool speaks(cart_rd_t v, const char *lang)
{
    return v.len >= 2u && memcmp(v.buf, lang, 2u) == 0 && (v.len == 2u || v.buf[2] == '-');
}

/* Head and languages. */
static cart_err_t look_into(rdr_dict_t *k, void *file, uint64_t size)
{
    uint8_t head[HEAD], meta[256];
    cart_err_t err = size < HEAD ? CART_ERR_FAULT : k->files.read_at(k->files.ctx, file, 0u, head, sizeof(head));
    if (err != CART_OK) return err;
    if (memcmp(head, "IKD1", 4u) != 0 || le32(head + HEAD - 4u) != ikb_crc32(head, HEAD - 4u)) return CART_ERR_FAULT;
    if (le16(head + 4) != 1u || head[7] != 0u) return CART_ERR_VERSION;
    k->commons = le32(head + 16);
    k->forms = le32(head + 20);
    k->blocks = le32(head + 24);
    uint64_t end = HEAD;
    for (uint32_t i = 0u; i < 5u; ++i) {
        k->at[i] = le32(head + 28u + 12u * i);
        k->size[i] = le32(head + 32u + 12u * i);
        k->crc[i] = le32(head + 36u + 12u * i);
        if (k->at[i] < end) return CART_ERR_FAULT;
        end = (uint64_t)k->at[i] + k->size[i];
    }
    if (end > size || le32(head + 8) != size || k->commons > k->size[COMMON] / ENTRY ||
        k->forms > k->size[FORMS] / ENTRY || k->blocks > k->size[INDEX] / BLOCK) {
        return CART_ERR_FAULT;
    }
    /* The languages come before what may be long. */
    const uint32_t n = k->size[META] < sizeof(meta) ? k->size[META] : (uint32_t)sizeof(meta);
    err = k->files.read_at(k->files.ctx, file, k->at[META], meta, n);
    if (err != CART_OK) return err;
    cart_rd_t r = cart_rd_init(meta, n), v;
    uint32_t tag;
    bool from = false, to = false;
    while (cart_iku_field(&r, &tag, &v)) {
        if (tag == M_FROM) from = speaks(v, "en");
        if (tag == M_TO) to = speaks(v, "zh");
    }
    return from && to ? CART_OK : CART_ERR_NOT_FOUND;
}

void rdr_dict_look(rdr_dict_t *k)
{
    if (k->part[0]) return; /* in use */
    k->name[0] = '\0';
    k->err = CART_ERR_NOT_FOUND;
    if (!k->files.open || !k->dirs.scan) return;
    char before[RDR_DICT_NAME] = "";
    for (;;) {
        next_t n = {.behind = before};
        if (k->dirs.scan(k->dirs.ctx, DIR, sizeof(DIR) - 2u, on_name, &n) != CART_OK || n.name[0] == '\0') return;
        void *file = NULL;
        uint64_t size = 0u;
        cart_err_t err = open_named(k, n.name, &file, &size);
        if (err == CART_OK) {
            err = look_into(k, file, size);
            k->files.close(k->files.ctx, file);
        }
        if (err == CART_OK) {
            memcpy(k->name, n.name, sizeof(k->name));
            k->file_size = size;
            k->err = CART_OK;
            return;
        }
        memcpy(before, n.name, sizeof(before));
    }
}

bool rdr_dict_there(const rdr_dict_t *k) { return k->name[0] != '\0'; }

/* ---- In memory ---- */

static void let_go(rdr_dict_t *k)
{
    for (uint32_t i = 0u; i < 3u; ++i) {
        give(k, k->part[i]);
        k->part[i] = NULL;
    }
}

void rdr_dict_free(rdr_dict_t *k)
{
    let_go(k);
    rdr_words_free(k);
    k->name[0] = '\0';
    k->err = CART_ERR_NOT_FOUND;
    atomic_store(&k->held, false);
}

static cart_err_t load(rdr_dict_t *k)
{
    void *file = NULL;
    uint64_t size = 0u;
    if ((uint64_t)k->size[COMMON] + k->size[FORMS] + k->size[INDEX] > KEEP_MAX) return CART_ERR_QUOTA;
    cart_err_t err = open_named(k, k->name, &file, &size);
    if (err != CART_OK) return err;
    if (size != k->file_size) err = CART_ERR_FAULT;
    for (uint32_t i = 0u; i < 3u && err == CART_OK; ++i) {
        const uint32_t n = k->size[COMMON + i];
        k->part[i] = (uint8_t *)take(k, n != 0u ? n : 1u);
        if (!k->part[i]) err = CART_ERR_NOMEM;
        else err = k->files.read_at(k->files.ctx, file, k->at[COMMON + i], k->part[i], n);
        if (err == CART_OK && ikb_crc32(k->part[i], n) != k->crc[COMMON + i]) err = CART_ERR_FAULT;
    }
    k->files.close(k->files.ctx, file);
    if (err != CART_OK) let_go(k);
    return err;
}

cart_err_t rdr_dict_load(rdr_dict_t *k)
{
    if (k->part[0] || k->err != CART_OK) return k->err;
    atomic_store(&k->held, true);
    k->err = load(k); /* not tried again with every page */
    if (k->err == CART_OK) rdr_words_load(k);
    return k->err;
}

/* ---- Words ---- */

uint32_t rdr_dict_normal(const char *s, uint32_t n, char out[RDR_WORD_MAX])
{
    uint32_t len = 0u;
    while (n != 0u && (uint8_t)s[n - 1u] <= ' ') --n;
    while (n != 0u && (uint8_t)s[0] <= ' ') ++s, --n;
    for (uint32_t i = 0u; i < n;) {
        if (len == RDR_WORD_MAX) return 0u;
        if (n - i >= 3u && memcmp(s + i, "\xE2\x80\x99", 3u) == 0) {
            out[len++] = '\'';
            i += 3u;
            continue;
        }
        out[len++] = (char)(s[i] >= 'A' && s[i] <= 'Z' ? s[i] + ('a' - 'A') : s[i]);
        ++i;
    }
    return len;
}

/* A string of a part; what would lie outside is empty. */
static cart_rd_t string_at(const rdr_dict_t *k, uint32_t part, uint32_t at, uint32_t n)
{
    const bool fits = at <= k->size[part] && n <= k->size[part] - at;
    return cart_rd_init(k->part[part - COMMON] + (fits ? at : 0u), fits ? n : 0u);
}

static int compare(cart_rd_t a, const char *w, uint32_t n)
{
    const size_t less = a.len < n ? a.len : n;
    const int c = less != 0u ? memcmp(a.buf, w, less) : 0;
    return c != 0 ? c : a.len < n ? -1 : a.len > n;
}

static const uint8_t *entry(const rdr_dict_t *k, uint32_t part, uint32_t i) { return k->part[part - COMMON] + i * ENTRY; }

/* How many come before the word or are it. */
static uint32_t upto(const rdr_dict_t *k, uint32_t part, uint32_t count, const char *w, uint32_t n, bool *is_last)
{
    uint32_t lo = 0u, hi = count;
    *is_last = false;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        const uint8_t *e = k->part[part - COMMON] + (size_t)mid * (part == INDEX ? BLOCK : ENTRY);
        const int c = compare(string_at(k, part, le32(e), part == INDEX ? le16(e + 4) : e[8]), w, n);
        if (c == 0) *is_last = true;
        if (c <= 0) lo = mid + 1u;
        else hi = mid;
    }
    return lo;
}

static uint32_t find(const rdr_dict_t *k, uint32_t part, uint32_t count, const char *w, uint32_t n)
{
    bool is = false;
    const uint32_t i = upto(k, part, count, w, n, &is);
    return is ? i - 1u : NONE;
}

typedef struct {
    uint32_t self, base; /* in COMMON, NONE = not there */
} found_t;

static found_t find_word(const rdr_dict_t *k, const char *w, uint32_t *n)
{
    found_t f = {NONE, NONE};
    for (;;) {
        f.self = find(k, COMMON, k->commons, w, *n);
        const uint32_t form = find(k, FORMS, k->forms, w, *n);
        if (form != NONE) f.base = le32(entry(k, FORMS, form) + 4);
        if (f.base >= k->commons) f.base = NONE;
        if (f.self != NONE || f.base != NONE) return f;
        /* Somebody's */
        if (*n > 2u && w[*n - 1u] == 's' && w[*n - 2u] == '\'') *n -= 2u;
        else if (*n > 1u && w[*n - 1u] == '\'') *n -= 1u;
        else return f;
    }
}

static cart_rd_t word_of(const rdr_dict_t *k, uint32_t i)
{
    const uint8_t *e = entry(k, COMMON, i);
    return string_at(k, COMMON, le32(e), e[8]);
}

static bool is_known(const rdr_dict_t *k, uint32_t i)
{
    const cart_rd_t w = word_of(k, i);
    return rdr_words_has(k, (const char *)w.buf, (uint32_t)w.len);
}

bool rdr_dict_gloss(const rdr_dict_t *k, const char *s, uint32_t n, uint32_t vocabulary, cart_rd_t *out)
{
    char w[RDR_WORD_MAX];
    if (!k->part[0]) return false;
    uint32_t len = rdr_dict_normal(s, n, w);
    const found_t f = find_word(k, w, &len);
    *out = cart_rd_init(NULL, 0u);
    for (uint32_t i = 0u; i < 2u; ++i) {
        const uint32_t at = i == 0u ? f.self : f.base;
        if (at == NONE) continue;
        const uint8_t *e = entry(k, COMMON, at);
        if (le32(e + 4) <= vocabulary || (e[9] & 1u) != 0u || is_known(k, at)) return false;
        if (out->len == 0u) *out = string_at(k, COMMON, le32(e) + e[8], le16(e + 10));
    }
    return out->len != 0u && cart_utf8_valid(out->buf, out->len);
}

cart_err_t rdr_dict_know(rdr_dict_t *k, const rdr_writer_t *by, const char *s, uint32_t n, bool on)
{
    char w[RDR_WORD_MAX];
    const cart_err_t err = rdr_dict_load(k);
    if (err != CART_OK) return err;
    uint32_t len = rdr_dict_normal(s, n, w);
    const found_t f = find_word(k, w, &len);
    if (f.self == NONE && f.base == NONE) return CART_ERR_NOT_FOUND;
    const cart_rd_t base = word_of(k, f.base != NONE ? f.base : f.self);
    /* Of a form with an entry of its own, both may have been marked. */
    if (!on && f.self != NONE && f.base != NONE && is_known(k, f.self)) {
        const cart_err_t self = rdr_words_set(k, by, w, len, false);
        if (self != CART_OK || !is_known(k, f.base)) return self;
    }
    return rdr_words_set(k, by, (const char *)base.buf, (uint32_t)base.len, on);
}

/* ---- Entries ---- */

/* The block the word would be in, unpacked. NULL with *err set. */
static uint8_t *read_block(const rdr_dict_t *k, const char *w, uint32_t n, uint32_t *raw_size, cart_err_t *err)
{
    bool is;
    const uint32_t i = upto(k, INDEX, k->blocks, w, n, &is);
    *err = CART_ERR_NOT_FOUND;
    if (i == 0u) return NULL;
    const uint8_t *e = k->part[INDEX - COMMON] + (size_t)(i - 1u) * BLOCK;
    const uint32_t at = le32(e + 8), size = le32(e + 12), raw = le32(e + 16);
    *raw_size = raw;
    *err = CART_ERR_FAULT;
    if (at > k->size[BLOCKS] || size > k->size[BLOCKS] - at || size == 0u || raw == 0u || raw > RAW_MAX || size > raw) return NULL;
    if (e[6] != IKB_CODEC_LZ4_RAW && (e[6] != IKB_CODEC_RAW || size != raw)) return NULL;
    void *file = NULL;
    uint64_t file_size = 0u;
    *err = open_named(k, k->name, &file, &file_size);
    if (*err != CART_OK) return NULL;
    uint8_t *packed = (uint8_t *)take(k, size), *out = NULL;
    if (!packed) *err = CART_ERR_NOMEM;
    else if (file_size != k->file_size) *err = CART_ERR_FAULT;
    else *err = k->files.read_at(k->files.ctx, file, (uint64_t)k->at[BLOCKS] + at, packed, size);
    k->files.close(k->files.ctx, file);
    if (*err == CART_OK && ikb_crc32(packed, size) != le32(e + 20)) *err = CART_ERR_FAULT;
    if (*err == CART_OK && e[6] == IKB_CODEC_RAW) return packed;
    if (*err == CART_OK) {
        out = (uint8_t *)take(k, raw);
        if (!out) *err = CART_ERR_NOMEM;
        else if (ikb_lz4_decode(packed, size, out, raw) != IKB_OK) *err = CART_ERR_FAULT;
    }
    give(k, packed);
    if (*err == CART_OK) return out;
    give(k, out);
    return NULL;
}

/* At most max bytes, in whole characters. */
static uint16_t put_text(cart_wr_t *w, cart_rd_t v, size_t max, bool more)
{
    const size_t before = w->len;
    if (v.len == 0u || !cart_utf8_valid(v.buf, v.len)) return 0u;
    if (more) max = max != 0u ? max - 1u : 0u;
    size_t n = v.len < max ? v.len : max;
    while (n != 0u && n != v.len && (v.buf[n] & 0xC0u) == 0x80u) --n;
    if (n != 0u && more) cart_wr_u8(w, '\n');
    cart_wr_bytes(w, v.buf, n);
    return (uint16_t)(w->len - before);
}

/* One field of all entries of this word, a line each. False if there are none. */
static bool collect(const uint8_t *raw, uint32_t size, const char *w, uint32_t n, uint32_t wanted, size_t max,
                    cart_wr_t *out, uint16_t *len)
{
    cart_rd_t r = cart_rd_init(raw, size);
    bool found = false;
    *len = 0u;
    while (r.pos != r.len) {
        const uint32_t bytes = cart_rd_u32(&r);
        const uint8_t *at = cart_rd_take(&r, bytes);
        if (r.bad) break;
        cart_rd_t e = cart_rd_init(at, bytes), v, text = cart_rd_init(NULL, 0u);
        uint32_t tag;
        bool is = false;
        while (cart_iku_field(&e, &tag, &v)) {
            if (tag == E_WORD) is = compare(v, w, n) == 0;
            if (tag == wanted) text = v;
        }
        if (!is) continue;
        found = true;
        const bool once = wanted != E_MEANING && wanted != E_DEFINITION;
        if (once && *len != 0u) continue;
        *len = (uint16_t)(*len + put_text(out, text, max - *len, *len != 0u));
    }
    return found;
}

static cart_err_t find_entry(const rdr_dict_t *k, const char *w, uint32_t n, cart_reader_word_t *head, cart_wr_t *text)
{
    uint32_t size = 0u;
    cart_err_t err = CART_OK;
    uint8_t *raw = read_block(k, w, n, &size, &err);
    if (!raw) return err;
    uint16_t *const len[4] = {&head->word_len, &head->phonetic_len, &head->meaning_len, &head->definition_len};
    static const uint16_t max[4] = {RDR_WORD_MAX, 128u, CART_READER_MEANING_MAX, CART_READER_MEANING_MAX};
    bool found = true;
    for (uint32_t i = 0u; i < 4u && found; ++i) {
        found = collect(raw, size, w, n, E_WRITTEN + i, max[i], text, len[i]);
        if (i == 0u && found && head->word_len == 0u) head->word_len = put_text(text, cart_rd_init((const uint8_t *)w, n), RDR_WORD_MAX, false);
    }
    give(k, raw);
    return found ? CART_OK : CART_ERR_NOT_FOUND;
}

cart_err_t rdr_dict_lookup(rdr_dict_t *k, const char *s, uint32_t n, cart_reader_word_t *head, cart_wr_t *text)
{
    char w[RDR_WORD_MAX];
    *head = (cart_reader_word_t){0};
    cart_err_t err = rdr_dict_load(k);
    if (err != CART_OK) return err;
    uint32_t len = rdr_dict_normal(s, n, w);
    const uint32_t whole = len;
    if (len == 0u) return CART_OK;
    const found_t f = find_word(k, w, &len);
    err = find_entry(k, w, whole, head, text);
    if (err == CART_ERR_NOT_FOUND && len != whole) err = find_entry(k, w, len, head, text);
    if (err == CART_ERR_NOT_FOUND && f.base != NONE) {
        const cart_rd_t base = word_of(k, f.base);
        err = find_entry(k, (const char *)base.buf, (uint32_t)base.len, head, text);
    }
    if (err != CART_OK && err != CART_ERR_NOT_FOUND) return err;
    if (err == CART_OK) head->flags |= CART_READER_WORD_FOUND;
    if (f.self == NONE && f.base == NONE) return CART_OK;
    head->flags |= CART_READER_WORD_COMMON;
    if ((f.self != NONE && is_known(k, f.self)) || (f.base != NONE && is_known(k, f.base))) head->flags |= CART_READER_WORD_KNOWN;
    return CART_OK;
}
