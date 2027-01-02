#include "rdr_priv.h"

#include "ikb/ikb_codec.h"

#include <string.h>

/* The words a person knows: the .ikw of InkBook, docs/companion-formats.md there,
 * sections 4 and 7. The whole file is in memory, a thousand words are 60 KB. Every
 * change writes it anew; fields and records this version does not know stay. */
#define KIND     CART_IKU_WORDS
#define PATH     "cartos/user/en.ikw"
#define WORK     "cartos/user/en.new"
#define ASIDE    "cartos/user/en.ikw.bad"
#define FILE_MAX 0x400000u

enum { W_WORD = 1, W_KNOWN = 2, W_UPDATED = 3, W_SEQUENCE = 4, W_DEVICE = 5 };

static void *take(const rdr_dict_t *k, size_t n) { return k->sys->alloc_fn(k->sys->ctx, n); }
static void  give(const rdr_dict_t *k, void *p) { k->sys->free_fn(k->sys->ctx, p); }

static uint32_t hash_of(const char *w, uint32_t n) { return (uint32_t)rdr_hash(0u, w, n); }

typedef struct {
    cart_rd_t word;
    bool      known, ok;
    uint32_t  sequence;
} record_t;

static record_t read_record(const uint8_t *at, uint32_t size)
{
    cart_rd_t r = cart_rd_init(at, size), v;
    record_t out = {.ok = true};
    uint32_t tag, seen = 0u;
    while (cart_iku_field(&r, &tag, &v)) {
        if (tag == 0u || tag > W_DEVICE || (seen & 1u << tag) != 0u) continue;
        seen |= 1u << tag;
        if (tag == W_WORD) out.word = v;
        else if (tag == W_KNOWN) out.known = cart_rd_u8(&v) == 1u;
        else if (tag == W_SEQUENCE) out.sequence = cart_rd_u32(&v);
        else continue;
        if (tag != W_WORD && !cart_rd_done(&v)) out.ok = false;
    }
    out.ok = out.ok && !r.bad && out.word.len != 0u && out.word.len <= RDR_WORD_MAX;
    return out;
}

/* Where the word would be among the known ones. */
static uint32_t place_of(const rdr_dict_t *k, uint32_t hash)
{
    uint32_t lo = 0u, hi = k->knowns;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (k->known[mid] < hash) lo = mid + 1u;
        else hi = mid;
    }
    return lo;
}

/* Two words with the same number would be known together: one in four thousand million. */
bool rdr_words_has(const rdr_dict_t *k, const char *w, uint32_t n)
{
    const uint32_t hash = hash_of(w, n), i = place_of(k, hash);
    return i < k->knowns && k->known[i] == hash;
}

static bool add(rdr_dict_t *k, uint32_t hash)
{
    const uint32_t i = place_of(k, hash);
    if (i < k->knowns && k->known[i] == hash) return true;
    if (k->knowns == k->known_cap) {
        const uint32_t cap = k->known_cap * 2u + 64u;
        uint32_t *p = (uint32_t *)take(k, cap * sizeof(p[0]));
        if (!p) return false;
        if (k->knowns != 0u) memcpy(p, k->known, k->knowns * sizeof(p[0]));
        give(k, k->known);
        k->known = p;
        k->known_cap = cap;
    }
    memmove(&k->known[i + 1u], &k->known[i], (k->knowns - i) * sizeof(k->known[0]));
    k->known[i] = hash;
    ++k->knowns;
    return true;
}

static void drop(rdr_dict_t *k, uint32_t hash)
{
    const uint32_t i = place_of(k, hash);
    if (i == k->knowns || k->known[i] != hash) return;
    --k->knowns;
    memmove(&k->known[i], &k->known[i + 1u], (k->knowns - i) * sizeof(k->known[0]));
}

void rdr_words_free(rdr_dict_t *k)
{
    give(k, k->known);
    give(k, k->file);
    k->known = NULL;
    k->file = NULL;
    k->knowns = k->known_cap = k->file_len = k->records = 0u;
    k->damaged = false;
}

/* NOT_FOUND: damaged. */
static cart_err_t index_all(rdr_dict_t *k)
{
    cart_iku_t h = {.book = 0u};
    if (k->file_len < CART_IKU_HEAD) return CART_ERR_NOT_FOUND;
    const cart_err_t err = cart_iku_decode(k->file, KIND, k->file_len, &h);
    if (err != CART_OK) return err;
    if (ikb_crc32(k->file + CART_IKU_HEAD, h.body) != h.crc) return CART_ERR_NOT_FOUND;
    cart_rd_t r = cart_rd_init(k->file + CART_IKU_HEAD, h.body);
    for (uint32_t i = 0u; i < h.records; ++i) {
        const uint32_t size = cart_rd_u32(&r);
        const uint8_t *at = cart_rd_take(&r, size);
        if (r.bad) return CART_ERR_NOT_FOUND;
        const record_t e = read_record(at, size);
        if (e.ok && e.known && !add(k, hash_of((const char *)e.word.buf, (uint32_t)e.word.len))) return CART_ERR_NOMEM;
    }
    k->records = h.records;
    return r.pos == r.len ? CART_OK : CART_ERR_NOT_FOUND;
}

void rdr_words_load(rdr_dict_t *k)
{
    void *file = NULL;
    uint64_t size = 0u;
    k->words_err = k->files.open(k->files.ctx, PATH, sizeof(PATH) - 1u, &file, &size);
    if (k->words_err == CART_ERR_NOT_FOUND) {
        k->words_err = CART_OK;
        return;
    }
    if (k->words_err != CART_OK) return;
    k->file = size != 0u && size <= FILE_MAX ? (uint8_t *)take(k, (size_t)size) : NULL;
    k->file_len = k->file ? (uint32_t)size : 0u;
    if (k->file) k->words_err = k->files.read_at(k->files.ctx, file, 0u, k->file, (size_t)size);
    else if (size != 0u) k->words_err = size > FILE_MAX ? CART_ERR_QUOTA : CART_ERR_NOMEM;
    k->files.close(k->files.ctx, file);
    if (k->words_err == CART_OK && k->file) k->words_err = index_all(k);
    if (k->words_err == CART_OK) return;
    if (k->words_err != CART_ERR_NOT_FOUND) { /* the file must stay as it is */
        const cart_err_t err = k->words_err;
        rdr_words_free(k);
        k->words_err = err;
        return;
    }
    k->words_err = CART_OK; /* kept until there is a new one */
    k->damaged = true;
    k->knowns = 0u;
}

static cart_err_t write_file(const rdr_dict_t *k, const char *name, size_t name_len, const uint8_t *data, size_t n)
{
    void *file = NULL;
    cart_err_t err = k->store.create(k->store.ctx, WORK, sizeof(WORK) - 1u, &file);
    if (err != CART_OK) return err;
    err = k->store.write_at(k->store.ctx, file, 0u, data, n);
    const cart_err_t end = k->store.finish(k->store.ctx, file, err == CART_OK ? name : NULL, err == CART_OK ? name_len : 0u);
    return err != CART_OK ? err : end;
}

static void put_tag(cart_wr_t *w, uint32_t tag, size_t len)
{
    cart_wr_u16(w, (uint16_t)tag);
    cart_wr_u16(w, (uint16_t)len);
}

static void put_record(cart_wr_t *w, const rdr_writer_t *by, const char *word, uint32_t n, bool on,
                       const uint8_t *old, uint32_t old_size)
{
    static const uint8_t nobody[sizeof(by->device)] = {0};
    const uint32_t sequence = old ? read_record(old, old_size).sequence : 0u;
    put_tag(w, W_WORD, n);
    cart_wr_bytes(w, (const uint8_t *)word, n);
    put_tag(w, W_KNOWN, 1u);
    cart_wr_u8(w, on ? 1u : 0u);
    put_tag(w, W_UPDATED, 8u);
    cart_wr_u32(w, (uint32_t)by->now);
    cart_wr_u32(w, (uint32_t)(by->now >> 32));
    put_tag(w, W_SEQUENCE, 4u);
    cart_wr_u32(w, sequence + 1u);
    if (memcmp(by->device, nobody, sizeof(nobody)) != 0) {
        put_tag(w, W_DEVICE, sizeof(by->device));
        cart_wr_bytes(w, by->device, sizeof(by->device));
    }
    cart_rd_t r = cart_rd_init(old, old ? old_size : 0u), v;
    uint32_t tag;
    while (cart_iku_field(&r, &tag, &v)) {
        if (tag != 0u && tag <= W_DEVICE) continue;
        put_tag(w, tag, v.len);
        cart_wr_bytes(w, v.buf, v.len);
    }
}

/* The record of this word with its size. False if there is none. */
static bool find_record(const rdr_dict_t *k, const char *word, uint32_t n, uint32_t *at, uint32_t *size)
{
    cart_rd_t r = cart_rd_init(k->file, k->file_len);
    (void)cart_rd_take(&r, CART_IKU_HEAD);
    for (uint32_t i = 0u; i < k->records; ++i) {
        *at = (uint32_t)r.pos;
        const uint32_t bytes = cart_rd_u32(&r);
        const uint8_t *p = cart_rd_take(&r, bytes);
        if (r.bad) return false;
        *size = bytes + 4u;
        const record_t e = read_record(p, bytes);
        if (e.ok && e.word.len == n && memcmp(e.word.buf, word, n) == 0) return true;
    }
    return false;
}

cart_err_t rdr_words_set(rdr_dict_t *k, const rdr_writer_t *by, const char *word, uint32_t n, bool on)
{
    if (!k->store.create) return CART_ERR_DENIED;
    if (k->words_err != CART_OK) return k->words_err;
    if (n == 0u || rdr_words_has(k, word, n) == on) return CART_OK;
    const uint32_t hash = hash_of(word, n);
    if (on && !add(k, hash)) return CART_ERR_NOMEM; /* the room first */
    if (on) drop(k, hash);
    cart_err_t err = CART_OK;
    if (k->damaged) {
        err = write_file(k, ASIDE, sizeof(ASIDE) - 1u, k->file, k->file_len);
        if (err != CART_OK) return err;
        give(k, k->file);
        k->file = NULL;
        k->file_len = k->records = 0u;
        k->damaged = false;
    }
    const uint32_t len = k->file ? k->file_len : CART_IKU_HEAD;
    uint32_t at = len, size = 0u;
    const bool old = find_record(k, word, n, &at, &size);
    if (!old) {
        at = len;
        size = 0u;
    }
    const size_t room = (size_t)len + 4u + 64u + n;
    if (room > FILE_MAX) return CART_ERR_QUOTA;
    uint8_t *to = (uint8_t *)take(k, room);
    if (!to) return CART_ERR_NOMEM;
    cart_wr_t w = cart_wr_init(to, room);
    cart_wr_zero(&w, CART_IKU_HEAD);
    if (k->file) cart_wr_bytes(&w, k->file + CART_IKU_HEAD, at - CART_IKU_HEAD);
    const size_t start = w.len;
    cart_wr_u32(&w, 0u);
    put_record(&w, by, word, n, on, old ? k->file + at + 4u : NULL, old ? size - 4u : 0u);
    cart_wr_t s = cart_wr_init(to + start, 4u);
    cart_wr_u32(&s, (uint32_t)(w.len - start - 4u));
    if (k->file) cart_wr_bytes(&w, k->file + at + size, len - at - size);
    const cart_iku_t h = {
        .records = k->records + (old ? 0u : 1u), .body = (uint32_t)(w.len - CART_IKU_HEAD),
        .crc = ikb_crc32(to + CART_IKU_HEAD, w.len - CART_IKU_HEAD)
    };
    cart_iku_encode(to, KIND, &h);
    err = w.bad ? CART_ERR_FAULT : write_file(k, PATH, sizeof(PATH) - 1u, to, w.len);
    if (err != CART_OK) {
        give(k, to);
        return err;
    }
    give(k, k->file);
    k->file = to;
    k->file_len = (uint32_t)w.len;
    k->records = h.records;
    if (on) (void)add(k, hash);
    else drop(k, hash);
    ++k->rev;
    return CART_OK;
}
