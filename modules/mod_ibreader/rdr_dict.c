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
    uint8_t *buf = k->scratch.look;
    const size_t cap = sizeof(k->scratch.look);
    cart_err_t err = size < HEAD ? CART_ERR_FAULT : k->files.read_at(k->files.ctx, file, 0u, buf, HEAD);
    if (err != CART_OK) return err;
    if (memcmp(buf, "IKD1", 4u) != 0 || le32(buf + HEAD - 4u) != ikb_crc32(buf, HEAD - 4u)) return CART_ERR_FAULT;
    if (le16(buf + 4) != 1u || buf[7] != 0u) return CART_ERR_VERSION;
    k->commons = le32(buf + 16);
    k->forms = le32(buf + 20);
    k->blocks = le32(buf + 24);
    uint64_t end = HEAD;
    for (uint32_t i = 0u; i < 5u; ++i) {
        k->at[i] = le32(buf + 28u + 12u * i);
        k->size[i] = le32(buf + 32u + 12u * i);
        k->crc[i] = le32(buf + 36u + 12u * i);
        if (k->at[i] < end) return CART_ERR_FAULT;
        end = (uint64_t)k->at[i] + k->size[i];
    }
    if (end > size || le32(buf + 8) != size || k->commons > k->size[COMMON] / ENTRY ||
        k->forms > k->size[FORMS] / ENTRY || k->blocks > k->size[INDEX] / BLOCK) {
        return CART_ERR_FAULT;
    }
    /* The languages come before what may be long. */
    const uint32_t n = k->size[META] < cap ? k->size[META] : (uint32_t)cap;
    err = k->files.read_at(k->files.ctx, file, k->at[META], buf, n);
    if (err != CART_OK) return err;
    cart_rd_t r = cart_rd_init(buf, n), v;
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
    for (;;) {
        next_t n = {.behind = k->name};
        if (k->dirs.scan(k->dirs.ctx, DIR, sizeof(DIR) - 2u, on_name, &n) != CART_OK || n.name[0] == '\0') {
            k->name[0] = '\0';
            return;
        }
        memcpy(k->name, n.name, sizeof(k->name));
        void *file = NULL;
        uint64_t size = 0u;
        cart_err_t err = open_named(k, k->name, &file, &size);
        if (err == CART_OK) {
            err = look_into(k, file, size);
            k->files.close(k->files.ctx, file);
        }
        if (err == CART_OK) {
            k->file_size = size;
            k->err = CART_OK;
            return;
        }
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
    give(k, k->block);
    k->block = NULL;
    k->asked = 0u;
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

/* Bytes of the white space here, 0 = none. */
static uint32_t space_at(const char *s, uint32_t n)
{
    if (n != 0u && (uint8_t)s[0] <= ' ') return 1u;
    if (n >= 2u && memcmp(s, "\xC2\xA0", 2u) == 0) return 2u;
    return n >= 3u && memcmp(s, "\xE2\x80\xA8", 3u) == 0 ? 3u : 0u;
}

uint32_t rdr_dict_normal(const char *s, uint32_t n, char out[RDR_WORD_MAX])
{
    uint32_t len = 0u;
    bool space = false;
    for (uint32_t i = 0u; i < n;) {
        const uint32_t skip = space_at(s + i, n - i);
        if (skip != 0u) {
            space = len != 0u;
            i += skip;
            continue;
        }
        if (len + (space ? 2u : 1u) > RDR_WORD_MAX) return 0u;
        if (space) out[len++] = ' ';
        space = false;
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

/* ---- Words in a text ---- */

/* The word behind this one in the same sentence piece: nothing but space between. */
static bool next_word(const rdr_text_t *t, uint32_t at, uint32_t *from, uint32_t *to)
{
    uint32_t i = at;
    while (i < t->size && t->text[i] != '\n') {
        const uint32_t skip = space_at(t->text + i, t->size - i);
        if (skip == 0u) break;
        i += skip;
    }
    if (i == at || i >= t->size || !rdr_is_letter(t->text, t->size, i)) return false;
    rdr_word_at(t->text, t->size, i, true, from, to);
    return *from == i;
}

/* And the one before it. */
static bool word_before(const rdr_text_t *t, uint32_t at, uint32_t *from, uint32_t *to)
{
    uint32_t i = at;
    for (;;) {
        uint32_t back = 1u;
        while (back <= 3u && back <= i && space_at(t->text + i - back, back) != back) ++back;
        if (back > 3u || back > i || t->text[i - back] == '\n') break;
        i -= back;
    }
    if (i == at || i == 0u) return false;
    do --i;
    while (i > 0u && ((uint8_t)t->text[i] & 0xC0u) == 0x80u);
    if (!rdr_is_letter(t->text, t->size, i)) return false;
    rdr_word_at(t->text, t->size, i, true, from, to);
    return true;
}

/* The word it is a form of, or the word. Lives as long as the dictionary, or w. */
static cart_rd_t base_of(const rdr_dict_t *k, const char *w, uint32_t n)
{
    const uint32_t form = find(k, FORMS, k->forms, w, n);
    const uint32_t base = form != NONE ? le32(entry(k, FORMS, form) + 4) : NONE;
    return base < k->commons ? word_of(k, base) : cart_rd_init((const uint8_t *)w, n);
}

static bool starts_with(cart_rd_t whole, cart_rd_t word)
{
    return word.len != 0u && whole.len >= word.len && memcmp(whole.buf, word.buf, word.len) == 0 &&
           (whole.len == word.len || whole.buf[word.len] == ' ');
}

/* What is left of a marked phrase is what comes behind this word, or forms of it. */
static bool goes_on(const rdr_dict_t *k, const rdr_text_t *t, uint32_t at, cart_rd_t rest, char w[RDR_WORD_MAX], uint32_t *end)
{
    while (rest.len != 0u) {
        uint32_t from, to;
        if (!next_word(t, at, &from, &to)) return false;
        const uint32_t n = rdr_dict_normal(t->text + from, to - from, w);
        const cart_rd_t self = cart_rd_init((const uint8_t *)w, n), base = base_of(k, w, n);
        const size_t used = starts_with(rest, self) ? self.len : starts_with(rest, base) ? base.len : 0u;
        if (used == 0u) return false;
        at = to;
        rest = used == rest.len ? cart_rd_init(NULL, 0u) : cart_rd_init(rest.buf + used + 1u, rest.len - used - 1u);
    }
    *end = at;
    return true;
}

/* The longest phrase that is marked and begins here, and ends before last. */
static bool phrase_at(rdr_dict_t *k, const rdr_text_t *t, uint32_t at, uint32_t last, uint32_t *to, cart_rd_t *gloss)
{
    char *w = k->scratch.word_buf[0];
    uint32_t from, end, longest = 0u;
    if (k->phrases == 0u) return false;
    rdr_word_at(t->text, t->size, at, true, &from, &end);
    if (from != at) return false;
    const uint32_t n = rdr_dict_normal(t->text + from, end - from, w);
    const cart_rd_t first[2] = {cart_rd_init((const uint8_t *)w, n), base_of(k, w, n)};
    for (uint32_t i = 0u; i < (first[1].buf == first[0].buf ? 1u : 2u); ++i) {
        uint32_t next = RDR_PHRASE_FIRST, stop;
        cart_rd_t rest, text;
        while (rdr_words_phrase(k, (const char *)first[i].buf, (uint32_t)first[i].len, &next, &rest, &text)) {
            if (!goes_on(k, t, end, rest, k->scratch.word_buf[1], &stop) || stop <= longest || stop > last) continue;
            longest = stop;
            *gloss = text;
        }
    }
    *to = longest;
    return longest != 0u;
}

bool rdr_dict_gloss(rdr_dict_t *k, const rdr_text_t *t, uint32_t at, uint32_t last, uint32_t vocabulary,
                    uint32_t *to, cart_rd_t *out)
{
    char *w = k->scratch.word_buf[0];
    uint32_t from;
    if (!k->part[0]) return false;
    if (phrase_at(k, t, at, last, to, out)) return true;
    rdr_word_at(t->text, t->size, at, false, &from, to);
    uint32_t len = rdr_dict_normal(t->text + at, *to - at, w);
    const found_t f = find_word(k, w, &len);
    cart_rd_t mine;
    uint32_t state = rdr_words_state(k, w, len, &mine);
    if (state == CART_READER_WORD_UNMARKED && f.base != NONE) {
        const cart_rd_t base = word_of(k, f.base);
        state = rdr_words_state(k, (const char *)base.buf, (uint32_t)base.len, &mine);
    }
    if (state == CART_READER_WORD_KNOWN) return false;
    *out = mine;
    for (uint32_t i = 0u; i < 2u; ++i) {
        const uint32_t n = i == 0u ? f.self : f.base;
        if (n == NONE) continue;
        const uint8_t *e = entry(k, COMMON, n);
        if (state == CART_READER_WORD_UNMARKED && (le32(e + 4) <= vocabulary || (e[9] & 1u) != 0u)) return false;
        if (out->len == 0u) *out = string_at(k, COMMON, le32(e) + e[8], le16(e + 10));
    }
    return out->len != 0u && cart_utf8_valid(out->buf, out->len);
}

bool rdr_dict_glossed(rdr_dict_t *k, const rdr_text_t *t, uint32_t at, uint32_t vocabulary, uint32_t *from, uint32_t *to)
{
    rdr_word_at(t->text, t->size, at, false, from, to);
    if (!rdr_is_letter(t->text, t->size, at)) return false;
    /* It may be in a phrase that begins before it. */
    uint32_t first, end, pos = *from;
    cart_rd_t gloss;
    rdr_word_at(t->text, t->size, at, true, &first, &end);
    for (uint32_t i = 0u; i < 8u && k->phrases != 0u && word_before(t, first, &first, &end); ++i) pos = first;
    while (pos < *from) {
        if (phrase_at(k, t, pos, t->size, &end, &gloss)) {
            if (end > *from) return true;
            pos = end;
        } else {
            rdr_word_at(t->text, t->size, pos, true, &first, &pos);
        }
        if (!next_word(t, pos, &pos, &end)) break;
    }
    return rdr_dict_gloss(k, t, *from, t->size, vocabulary, &end, &gloss);
}

/* ---- Entries ---- */

/* A block, unpacked. NULL with *err set. */
static uint8_t *read_block(const rdr_dict_t *k, uint32_t i, uint32_t *raw_size, cart_err_t *err)
{
    const uint8_t *e = k->part[INDEX - COMMON] + (size_t)i * BLOCK;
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

/* The block the word would be in, which stays until another is wanted. */
static cart_err_t want_block(rdr_dict_t *k, const char *w, uint32_t n)
{
    bool is;
    const uint32_t i = upto(k, INDEX, k->blocks, w, n, &is);
    if (i == 0u) return CART_ERR_NOT_FOUND;
    if (k->block && k->block_no == i - 1u) return CART_OK;
    give(k, k->block);
    cart_err_t err = CART_OK;
    k->block = read_block(k, i - 1u, &k->block_size, &err);
    k->block_no = i - 1u;
    return err;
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

static cart_err_t has_entry(rdr_dict_t *k, const char *w, uint32_t n, bool *has)
{
    uint16_t none;
    cart_wr_t nowhere = cart_wr_init(NULL, 0u);
    *has = false;
    const cart_err_t err = want_block(k, w, n);
    if (err == CART_OK) *has = collect(k->block, k->block_size, w, n, 0u, 0u, &nowhere, &none);
    return err == CART_ERR_NOT_FOUND ? CART_OK : err;
}

/* ---- What a tap may mean ---- */

/* Adds it if the dictionary has it: phrases in the order of their length. */
static cart_err_t offer(rdr_dict_t *k, const char *w, uint32_t n, uint32_t words, uint32_t from, uint32_t to, bool *taken)
{
    *taken = false;
    if (n == 0u || n > RDR_ENTRY_MAX) return CART_OK;
    for (uint32_t i = 0u; i < k->found; ++i) {
        if (k->entry[i].len == n && memcmp(k->entry[i].word, w, n) == 0) return CART_OK;
    }
    uint32_t at = k->found;
    while (words > 1u && at > 0u && k->entry[at - 1u].words > 1u && k->entry[at - 1u].words < words) --at;
    if (at == CART_READER_ENTRIES) return CART_OK;
    bool has;
    const cart_err_t err = has_entry(k, w, n, &has);
    if (err != CART_OK || !has) return err;
    if (k->found < CART_READER_ENTRIES) ++k->found;
    memmove(&k->entry[at + 1u], &k->entry[at], (k->found - at - 1u) * sizeof(k->entry[0]));
    rdr_sense_t *e = &k->entry[at];
    *e = (rdr_sense_t){.len = (uint8_t)n, .words = (uint8_t)words, .from = from, .to = to};
    memcpy(e->word, w, n);
    *taken = true;
    return CART_OK;
}

typedef struct { uint32_t from, to; } span_t;

/* As it stands, its first word without an ending, or all of them. */
static uint32_t written(const rdr_dict_t *k, const rdr_text_t *t, const span_t *s, uint32_t count, uint32_t bases,
                        char w[RDR_WORD_MAX], char *out)
{
    uint32_t len = 0u;
    for (uint32_t i = 0u; i < count; ++i) {
        const uint32_t n = rdr_dict_normal(t->text + s[i].from, s[i].to - s[i].from, w);
        const cart_rd_t v = i < bases ? base_of(k, w, n) : cart_rd_init((const uint8_t *)w, n);
        if (v.len == 0u || len + v.len + 1u > RDR_ENTRY_MAX + 1u) return 0u;
        if (i != 0u) out[len++] = ' ';
        if (len + v.len > RDR_ENTRY_MAX) return 0u;
        memcpy(out + len, v.buf, v.len);
        len += (uint32_t)v.len;
    }
    return len;
}

static cart_err_t offer_phrase(rdr_dict_t *k, const rdr_text_t *t, const span_t *s, uint32_t count)
{
    const uint32_t bases[3] = {0u, 1u, count};
    char w[RDR_ENTRY_MAX + 1u];
    bool taken = false;
    cart_err_t err = CART_OK;
    for (uint32_t i = 0u; i < 3u && !taken && err == CART_OK; ++i) {
        const uint32_t n = written(k, t, s, count, bases[i], k->scratch.word_buf[0], w);
        err = offer(k, w, n, count, s[0].from, s[count - 1u].to, &taken);
    }
    return err;
}

/* Two to five words around this one. */
static cart_err_t offer_phrases(rdr_dict_t *k, const rdr_text_t *t, uint32_t from, uint32_t to)
{
    enum { BEFORE = 4u };
    span_t s[2u * BEFORE + 1u];
    uint32_t first = BEFORE, last = BEFORE;
    rdr_word_at(t->text, t->size, from, true, &s[BEFORE].from, &s[BEFORE].to);
    if (s[BEFORE].from > from || s[BEFORE].to < to) return CART_OK;
    while (first > 0u && word_before(t, s[first].from, &s[first - 1u].from, &s[first - 1u].to)) --first;
    while (last < 2u * BEFORE && next_word(t, s[last].to, &s[last + 1u].from, &s[last + 1u].to)) ++last;
    for (uint32_t i = first; i <= BEFORE; ++i) {
        const uint32_t end = last < i + BEFORE ? last : i + BEFORE;
        for (uint32_t e = end; e > i && e >= BEFORE; --e) {
            const cart_err_t err = offer_phrase(k, t, &s[i], e - i + 1u);
            if (err != CART_OK) return err;
        }
    }
    return CART_OK;
}

static cart_err_t offer_word(rdr_dict_t *k, const rdr_ask_t *a)
{
    char *w = k->scratch.word_buf[0];
    bool taken;
    const uint32_t from = a->at.offset, to = from + a->length, whole = rdr_dict_normal(a->t.text + from, a->length, w);
    uint32_t len = whole;
    const found_t f = find_word(k, w, &len);
    cart_err_t err = CART_OK;
    if (f.base != NONE) {
        const cart_rd_t base = word_of(k, f.base);
        err = offer(k, (const char *)base.buf, (uint32_t)base.len, 1u, from, to, &taken);
    }
    if (err == CART_OK) err = offer(k, w, whole, 1u, from, to, &taken);
    if (err == CART_OK && len != whole && !taken) err = offer(k, w, len, 1u, from, to, &taken);
    if (err == CART_OK) err = offer_phrases(k, &a->t, from, to);
    /* Of a word that everybody knows the phrase is what is wanted. */
    uint32_t rank = UINT32_MAX;
    if (f.self != NONE) rank = le32(entry(k, COMMON, f.self) + 4);
    if (f.base != NONE && le32(entry(k, COMMON, f.base) + 4) < rank) rank = le32(entry(k, COMMON, f.base) + 4);
    k->suits = 0u;
    if (a->vocabulary == 0u || rank > a->vocabulary) return err;
    while (k->suits < k->found && k->entry[k->suits].words == 1u) ++k->suits;
    if (k->suits == k->found) k->suits = 0u;
    return err;
}

/* Several words, as they were selected. */
static cart_err_t offer_selection(rdr_dict_t *k, const rdr_ask_t *a)
{
    span_t s[8];
    uint32_t n = 0u;
    const uint32_t from = a->at.offset, to = from + a->length;
    bool taken;
    k->suits = 0u;
    s[0] = (span_t){from, from};
    for (uint32_t at = from; at < to; ) {
        uint32_t f, e;
        if (n == 0u) rdr_word_at(a->t.text, a->t.size, at, true, &f, &e);
        else if (!next_word(&a->t, at, &f, &e)) break;
        if (n == 8u || e > to) break;
        s[n++] = (span_t){f, at = e};
    }
    if (n > 1u && s[n - 1u].to == to) return offer_phrase(k, &a->t, s, n);
    char *w = k->scratch.word_buf[0];
    return offer(k, w, rdr_dict_normal(a->t.text + from, a->length, w), 2u, from, to, &taken);
}

static bool one_word(const rdr_ask_t *a)
{
    for (uint32_t i = 0u; i < a->length; ++i) {
        if (space_at(a->t.text + a->at.offset + i, a->length - i) != 0u) return false;
    }
    return true;
}

static cart_err_t find_entries(rdr_dict_t *k, const rdr_ask_t *a)
{
    const uint64_t ask[5] = {a->book, a->at.chapter, a->at.offset, a->length, a->vocabulary};
    const uint64_t key = rdr_hash(0u, ask, sizeof(ask)) | 1u;
    if (key == k->asked) return CART_OK;
    k->asked = 0u;
    k->found = 0u;
    const cart_err_t err = one_word(a) ? offer_word(k, a) : offer_selection(k, a);
    if (err == CART_OK) k->asked = key;
    return err;
}

static uint32_t chosen(const rdr_dict_t *k, uint32_t index) { return index < k->found ? index : k->suits; }

cart_err_t rdr_dict_lookup(rdr_dict_t *k, const rdr_ask_t *a, uint32_t index, cart_reader_word_t *head, cart_wr_t *text)
{
    *head = (cart_reader_word_t){0};
    cart_err_t err = rdr_dict_load(k);
    if (err == CART_OK) err = find_entries(k, a);
    if (err != CART_OK || k->found == 0u) return err;
    const rdr_sense_t *e = &k->entry[chosen(k, index)];
    err = want_block(k, e->word, e->len);
    if (err != CART_OK) return err;
    for (uint32_t i = 0u; i < k->found; ++i) {
        if (i != 0u) cart_wr_u8(text, '\n');
        cart_wr_bytes(text, (const uint8_t *)k->entry[i].word, k->entry[i].len);
    }
    head->names_len = (uint16_t)text->len;
    uint16_t *const len[4] = {&head->word_len, &head->phonetic_len, &head->meaning_len, &head->definition_len};
    static const uint16_t max[4] = {RDR_WORD_MAX, 128u, CART_READER_MEANING_MAX, CART_READER_MEANING_MAX};
    for (uint32_t i = 0u; i < 4u; ++i) {
        (void)collect(k->block, k->block_size, e->word, e->len, E_WRITTEN + i, max[i], text, len[i]);
        if (i == 0u && head->word_len == 0u) head->word_len = put_text(text, cart_rd_init((const uint8_t *)e->word, e->len), RDR_WORD_MAX, false);
    }
    cart_rd_t gloss;
    head->count = (uint16_t)k->found;
    head->index = (uint16_t)chosen(k, index);
    head->state = (uint16_t)(rdr_words_can(k) != CART_OK ? CART_READER_WORD_FIXED : rdr_words_state(k, e->word, e->len, &gloss));
    return CART_OK;
}

/* ---- Marks ---- */

static bool is_any(const char *s, size_t n, const char *const *of, size_t *len)
{
    for (; *of; ++of) {
        *len = strlen(*of);
        if (*len <= n && memcmp(s, *of, *len) == 0) return true;
    }
    return false;
}

/* The first meaning that is short and Chinese, as ecdict2ikd of InkBook has them;
 * or else as much as there is room for. */
static uint32_t short_meaning(const char *s, size_t n, char out[RDR_GLOSS_MAX])
{
    static const char *const ends[] = {",", ";", "，", "；", "、", "/", "。", "\n", "|", ":", NULL};
    static const char *const open[] = {"(", "[", "（", "【", "<", "{", NULL}, *const shut[] = {")", "]", "）", "】", ">", "}", NULL};
    uint32_t len = 0u, chars = 0u, first = 0u;
    bool fits = true, line = true;
    size_t skip = 0u;
    for (size_t i = 0u; i <= n;) {
        if (line) { /* behind "vt. " */
            size_t p = i;
            while (p < n && s[p] >= 'a' && s[p] <= 'z') ++p;
            if (p != i && p - i <= 6u && p < n && s[p] == '.') i = p + 1u;
            line = false;
        }
        if (i == n || is_any(s + i, n - i, ends, &skip)) {
            if (fits && len != 0u && chars <= 7u) return len;
            if (i == n) break;
            line = s[i] == '\n';
            i += skip;
            len = chars = 0u;
            fits = true;
            continue;
        }
        if (is_any(s + i, n - i, open, &skip)) {
            size_t p = i + skip;
            while (p < n && s[p] != '\n' && !is_any(s + p, n - p, shut, &skip)) ++p;
            if (p < n && s[p] != '\n') {
                i = p + skip;
                continue;
            }
            skip = 1u;
        }
        const uint8_t c = (uint8_t)s[i];
        size_t bytes = c < 0x80u ? 1u : c < 0xE0u ? 2u : c < 0xF0u ? 3u : 4u;
        if (bytes > n - i) bytes = n - i;
        if (c != ' ') {
            if ((c < 0xE4u || c > 0xE9u) && !(bytes == 3u && memcmp(s + i, "…", 3u) == 0)) fits = false;
            if (len + bytes > 48u) fits = false;
            if (fits) {
                memcpy(out + len, s + i, bytes);
                len += (uint32_t)bytes;
                ++chars;
            }
        }
        i += bytes;
    }
    /* Nothing so short: the beginning of the first line. */
    while (first < n && first < RDR_GLOSS_MAX / 2u && s[first] != '\n') ++first;
    while (first > 0u && first < n && ((uint8_t)s[first] & 0xC0u) == 0x80u) --first;
    memcpy(out, s, first);
    return first;
}

cart_err_t rdr_dict_entry(rdr_dict_t *k, const rdr_ask_t *a, uint32_t index, const rdr_sense_t **out)
{
    cart_err_t err = rdr_dict_load(k);
    if (err == CART_OK) err = find_entries(k, a);
    if (err != CART_OK) return err;
    if (index >= k->found) return CART_ERR_NOT_FOUND;
    *out = &k->entry[index];
    return CART_OK;
}

/* One that the common words have no meaning for brings its own. */
static cart_err_t gloss_of(rdr_dict_t *k, const rdr_sense_t *e, char out[RDR_GLOSS_MAX], uint32_t *len)
{
    *len = 0u;
    const uint32_t i = find(k, COMMON, k->commons, e->word, e->len);
    if (i != NONE && le16(entry(k, COMMON, i) + 10) != 0u) return CART_OK;
    cart_err_t err = want_block(k, e->word, e->len);
    if (err != CART_OK) return err;
    char *text = (char *)take(k, CART_READER_MEANING_MAX);
    if (!text) return CART_ERR_NOMEM;
    uint16_t n = 0u;
    cart_wr_t w = cart_wr_init((uint8_t *)text, CART_READER_MEANING_MAX);
    (void)collect(k->block, k->block_size, e->word, e->len, E_MEANING, CART_READER_MEANING_MAX, &w, &n);
    *len = short_meaning(text, n, out);
    give(k, text);
    return CART_OK;
}

cart_err_t rdr_dict_mark(rdr_dict_t *k, const rdr_writer_t *by, const rdr_sense_t *e, uint32_t state, rdr_told_t *told)
{
    char gloss[RDR_GLOSS_MAX];
    uint32_t n = 0u;
    if (state == CART_READER_WORD_UNKNOWN) {
        const cart_err_t err = gloss_of(k, e, gloss, &n);
        if (err != CART_OK) return err;
    }
    told->gloss = cart_rd_init((const uint8_t *)gloss, n);
    return rdr_words_set(k, by, e->word, e->len, state, told);
}
