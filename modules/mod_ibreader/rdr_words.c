#include "rdr_priv.h"

#include "ikb/ikb_codec.h"

#include <string.h>

/* What a person knows and does not: the .ikw of InkBook, docs/companion-formats.md
 * there, sections 4 and 7. The whole file is in memory, a thousand words with their
 * sentences are 200 KB. A change makes it anew there, and it is written a little
 * later; fields and records this version does not know stay. */
#define KIND     CART_IKU_WORDS
#define PATH     "cartos/user/en.ikw"
#define WORK     "cartos/user/en.new"
#define ASIDE    "cartos/user/en.ikw.bad"
#define FILE_MAX 0x400000u
#define LATER_US 5000000u
#define NEVER    UINT64_MAX

enum {
    W_WORD = 1, W_STATE = 2, W_UPDATED = 3, W_SEQUENCE = 4, W_DEVICE = 5, W_GLOSS = 6,
    W_SENTENCE = 7, W_SURFACE = 8, W_BOOK = 9, W_TITLE = 10, W_POSITION = 11
};

static void *take(const rdr_dict_t *k, size_t n) { return k->sys->alloc_fn(k->sys->ctx, n); }
static void  give(const rdr_dict_t *k, void *p) { k->sys->free_fn(k->sys->ctx, p); }
static void  lock(const rdr_dict_t *k) { k->sys->lock_fn(k->sys->ctx); }
static void  unlock(const rdr_dict_t *k) { k->sys->unlock_fn(k->sys->ctx); }

static uint32_t hash_of(const void *w, size_t n) { return (uint32_t)rdr_hash(0u, w, n); }

typedef struct {
    cart_rd_t word, gloss;
    uint32_t  state, sequence;
    bool      told; /* where it was met */
    bool      ok;
} record_t;

static record_t read_record(const uint8_t *at, uint32_t size)
{
    cart_rd_t r = cart_rd_init(at, size), v;
    record_t out = {.ok = true};
    uint32_t tag, seen = 0u;
    while (cart_iku_field(&r, &tag, &v)) {
        if (tag == 0u || tag > W_POSITION || (seen & 1u << tag) != 0u) continue;
        seen |= 1u << tag;
        if (tag == W_WORD) out.word = v;
        else if (tag == W_GLOSS) out.gloss = v;
        else if (tag == W_STATE || tag == W_SEQUENCE) {
            *(tag == W_STATE ? &out.state : &out.sequence) = tag == W_STATE ? cart_rd_u8(&v) : cart_rd_u32(&v);
            if (!cart_rd_done(&v)) out.ok = false;
        } else if (tag >= W_SENTENCE) out.told = true;
    }
    if (out.state > CART_READER_WORD_UNKNOWN) out.state = CART_READER_WORD_UNMARKED;
    if (out.gloss.len > RDR_GLOSS_MAX || !cart_utf8_valid(out.gloss.buf, out.gloss.len)) out.gloss.len = 0u;
    out.ok = out.ok && !r.bad && out.word.len != 0u && out.word.len <= RDR_WORD_MAX;
    return out;
}

static uint32_t size_at(const rdr_dict_t *k, uint32_t at)
{
    cart_rd_t r = cart_rd_init(k->file + at, 4u);
    return cart_rd_u32(&r);
}
static record_t record_at(const rdr_dict_t *k, uint32_t at) { return read_record(k->file + at + 4u, size_at(k, at)); }

/* ---- In order ---- */

static bool before(rdr_word_t a, rdr_word_t b) { return a.hash != b.hash ? a.hash < b.hash : a.at < b.at; }

static void sink(rdr_word_t *w, uint32_t i, uint32_t n)
{
    const rdr_word_t x = w[i];
    for (uint32_t k; (k = 2u * i + 1u) < n; i = k) {
        if (k + 1u < n && before(w[k], w[k + 1u])) ++k;
        if (!before(x, w[k])) break;
        w[i] = w[k];
    }
    w[i] = x;
}

static void sort(rdr_word_t *w, uint32_t n)
{
    for (uint32_t i = n / 2u; i-- > 0u;) sink(w, i, n);
    while (n > 1u) {
        const rdr_word_t last = w[--n];
        w[n] = w[0];
        w[0] = last;
        sink(w, 0u, n);
    }
}

/* The first with this hash, or where it would be. */
static uint32_t place_of(const rdr_word_t *w, uint32_t n, uint32_t hash)
{
    uint32_t lo = 0u, hi = n;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (w[mid].hash < hash) lo = mid + 1u;
        else hi = mid;
    }
    return lo;
}

static bool room_for(const rdr_dict_t *k, rdr_word_t **list, uint32_t n, uint32_t *cap)
{
    if (n < *cap) return true;
    const uint32_t more = *cap * 2u + 64u;
    rdr_word_t *p = (rdr_word_t *)take(k, more * sizeof(p[0]));
    if (!p) return false;
    if (n != 0u) memcpy(p, *list, n * sizeof(p[0]));
    give(k, *list);
    *list = p;
    *cap = more;
    return true;
}

/* The first of them. False if there is none. */
static bool find(const rdr_dict_t *k, const char *word, uint32_t n, uint32_t *at, record_t *out)
{
    const uint32_t hash = hash_of(word, n);
    for (uint32_t i = place_of(k->word, k->words, hash); i < k->words && k->word[i].hash == hash; ++i) {
        *out = record_at(k, k->word[i].at);
        *at = k->word[i].at;
        if (out->word.len == n && memcmp(out->word.buf, word, n) == 0) return true;
    }
    return false;
}

uint32_t rdr_words_state(const rdr_dict_t *k, const char *w, uint32_t n, cart_rd_t *gloss)
{
    record_t r;
    uint32_t at;
    *gloss = cart_rd_init(NULL, 0u);
    if (n == 0u || !find(k, w, n, &at, &r)) return CART_READER_WORD_UNMARKED;
    if (r.state == CART_READER_WORD_UNKNOWN) *gloss = r.gloss;
    return r.state;
}

bool rdr_words_phrase(const rdr_dict_t *k, const char *first, uint32_t n, uint32_t *i, cart_rd_t *phrase, cart_rd_t *gloss)
{
    const uint32_t hash = hash_of(first, n);
    if (*i == RDR_PHRASE_FIRST) *i = place_of(k->phrase, k->phrases, hash);
    for (; *i < k->phrases && k->phrase[*i].hash == hash; ++*i) {
        const record_t r = record_at(k, k->phrase[*i].at);
        if (r.word.len <= n || r.word.buf[n] != ' ' || memcmp(r.word.buf, first, n) != 0) continue;
        *phrase = cart_rd_init(r.word.buf + n + 1u, r.word.len - n - 1u);
        *gloss = r.gloss;
        ++*i;
        return true;
    }
    return false;
}

/* By their first words: those that are unknown and can be explained. */
static bool gather_phrases(rdr_dict_t *k)
{
    k->phrases = 0u;
    for (uint32_t i = 0u; i < k->words; ++i) {
        const record_t r = record_at(k, k->word[i].at);
        const uint8_t *space = (const uint8_t *)memchr(r.word.buf, ' ', r.word.len);
        if (!space || r.state != CART_READER_WORD_UNKNOWN || r.gloss.len == 0u) continue;
        if (!room_for(k, &k->phrase, k->phrases, &k->phrase_cap)) return false;
        k->phrase[k->phrases++] = (rdr_word_t){hash_of(r.word.buf, (size_t)(space - r.word.buf)), k->word[i].at};
    }
    sort(k->phrase, k->phrases);
    return true;
}

/* ---- The file ---- */

static void let_go_of_file(rdr_dict_t *k, uint8_t *instead, uint32_t len)
{
    lock(k);
    uint8_t *old = k->file;
    k->file = instead;
    k->file_len = len;
    if (old && old == k->writing) { /* whoever writes it frees it */
        k->orphan = true;
        old = NULL;
    }
    unlock(k);
    give(k, old);
}

void rdr_words_free(rdr_dict_t *k)
{
    let_go_of_file(k, NULL, 0u);
    give(k, k->word);
    give(k, k->phrase);
    k->word = k->phrase = NULL;
    k->words = k->word_cap = k->phrases = k->phrase_cap = k->records = 0u;
    k->damaged = false;
    lock(k);
    k->unsaved = false;
    unlock(k);
}

/* NOT_FOUND: damaged. */
static cart_err_t index_all(rdr_dict_t *k)
{
    cart_iku_t h = {.book = 0u};
    if (k->file_len < CART_IKU_HEAD) return CART_ERR_NOT_FOUND;
    const cart_err_t err = cart_iku_decode(k->file, KIND, k->file_len, &h);
    if (err != CART_OK) return err;
    if (ikb_crc32(k->file + CART_IKU_HEAD, h.body) != h.crc) return CART_ERR_NOT_FOUND;
    cart_rd_t r = cart_rd_init(k->file, k->file_len);
    (void)cart_rd_take(&r, CART_IKU_HEAD);
    for (uint32_t i = 0u; i < h.records; ++i) {
        const uint32_t at = (uint32_t)r.pos, size = cart_rd_u32(&r);
        const uint8_t *p = cart_rd_take(&r, size);
        if (r.bad) return CART_ERR_NOT_FOUND;
        const record_t e = read_record(p, size);
        if (!e.ok) continue;
        if (!room_for(k, &k->word, k->words, &k->word_cap)) return CART_ERR_NOMEM;
        k->word[k->words++] = (rdr_word_t){hash_of(e.word.buf, e.word.len), at};
    }
    k->records = h.records;
    if (r.pos != r.len) return CART_ERR_NOT_FOUND;
    sort(k->word, k->words);
    return gather_phrases(k) ? CART_OK : CART_ERR_NOMEM;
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
    k->words = k->phrases = 0u;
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

void rdr_words_save(rdr_dict_t *k)
{
    lock(k);
    uint8_t *data = k->unsaved && !k->writing ? k->file : NULL;
    const uint32_t len = k->file_len;
    k->writing = data ? data : k->writing;
    if (data) k->unsaved = false;
    unlock(k);
    if (!data) return;
    const bool ok = write_file(k, PATH, sizeof(PATH) - 1u, data, len) == CART_OK;
    lock(k);
    const bool orphan = k->orphan;
    k->writing = NULL;
    k->orphan = false;
    if (!ok && !k->unsaved && !orphan) { /* once more when the book is closed */
        k->unsaved = true;
        k->due = NEVER;
    }
    unlock(k);
    if (orphan) give(k, data);
}

void rdr_words_hurry(rdr_dict_t *k)
{
    lock(k);
    k->due = 0u;
    unlock(k);
}

uint64_t rdr_words_wait(const rdr_dict_t *k)
{
    lock(k);
    const uint64_t now = k->sys->now_us(k->sys->ctx), due = k->unsaved ? k->due : NEVER;
    unlock(k);
    return due == NEVER ? NEVER : due <= now ? 0u : due - now;
}

bool rdr_words_busy(const rdr_dict_t *k)
{
    lock(k);
    const bool busy = k->writing != NULL || (k->unsaved && k->due == 0u);
    unlock(k);
    return busy;
}

/* ---- Changes ---- */

static void put_field(cart_wr_t *w, uint32_t tag, const void *data, size_t len)
{
    if (len == 0u) return;
    cart_wr_u16(w, (uint16_t)tag);
    cart_wr_u16(w, (uint16_t)len);
    cart_wr_bytes(w, (const uint8_t *)data, len);
}

static void put_number(cart_wr_t *w, uint32_t tag, uint64_t v, uint32_t bytes)
{
    uint8_t le[8];
    for (uint32_t i = 0u; i < bytes; ++i) le[i] = (uint8_t)(v >> 8u * i);
    put_field(w, tag, le, bytes);
}

static void put_record(cart_wr_t *w, const rdr_writer_t *by, const char *word, uint32_t n, uint32_t state,
                       const rdr_told_t *told, const uint8_t *old, uint32_t old_size)
{
    static const uint8_t nobody[sizeof(by->device)] = {0};
    const record_t was = old ? read_record(old, old_size) : (record_t){0};
    put_field(w, W_WORD, word, n);
    put_number(w, W_STATE, state, 1u);
    put_number(w, W_UPDATED, by->now, 8u);
    put_number(w, W_SEQUENCE, was.sequence + 1u, 4u);
    if (memcmp(by->device, nobody, sizeof(nobody)) != 0) put_field(w, W_DEVICE, by->device, sizeof(by->device));
    const bool unknown = state == CART_READER_WORD_UNKNOWN;
    if (unknown && was.gloss.len == 0u) put_field(w, W_GLOSS, told->gloss.buf, told->gloss.len);
    if (unknown && !was.told) { /* of the first time only */
        put_field(w, W_SENTENCE, told->sentence.buf, told->sentence.len);
        put_field(w, W_SURFACE, told->surface.buf, told->surface.len);
        if (told->book != 0u) put_number(w, W_BOOK, told->book, 8u);
        put_field(w, W_TITLE, told->title, strlen(told->title));
        put_field(w, W_POSITION, told->position, told->position_len);
    }
    cart_rd_t r = cart_rd_init(old, old ? old_size : 0u), v;
    uint32_t tag;
    while (cart_iku_field(&r, &tag, &v)) {
        if ((tag != 0u && tag <= W_DEVICE) || (tag == W_GLOSS && was.gloss.len == 0u)) continue;
        cart_wr_u16(w, (uint16_t)tag);
        cart_wr_u16(w, (uint16_t)v.len);
        cart_wr_bytes(w, v.buf, v.len);
    }
}

static cart_err_t put_aside(rdr_dict_t *k)
{
    const cart_err_t err = write_file(k, ASIDE, sizeof(ASIDE) - 1u, k->file, k->file_len);
    if (err != CART_OK) return err;
    let_go_of_file(k, NULL, 0u);
    k->records = 0u;
    k->damaged = false;
    return CART_OK;
}

cart_err_t rdr_words_can(const rdr_dict_t *k) { return !k->store.create ? CART_ERR_DENIED : k->words_err; }

cart_err_t rdr_words_set(rdr_dict_t *k, const rdr_writer_t *by, const char *word, uint32_t n, uint32_t state,
                         const rdr_told_t *told)
{
    cart_err_t err = rdr_words_can(k);
    if (err != CART_OK) return err;
    record_t was = {0};
    uint32_t at = 0u;
    const bool old = find(k, word, n, &at, &was);
    if (n == 0u || was.state == state) return CART_OK;
    /* The room first */
    if (!room_for(k, &k->word, k->words, &k->word_cap) || !room_for(k, &k->phrase, k->phrases, &k->phrase_cap)) return CART_ERR_NOMEM;
    if (k->damaged && (err = put_aside(k)) != CART_OK) return err;
    const uint32_t len = k->file ? k->file_len : CART_IKU_HEAD, size = old ? size_at(k, at) + 4u : 0u;
    if (!old) at = len;
    const size_t room = (size_t)len + 128u + n + told->gloss.len + told->sentence.len + told->surface.len +
                        strlen(told->title) + told->position_len;
    if (room > FILE_MAX) return CART_ERR_QUOTA;
    uint8_t *to = (uint8_t *)take(k, room);
    if (!to) return CART_ERR_NOMEM;
    cart_wr_t w = cart_wr_init(to, room);
    cart_wr_zero(&w, CART_IKU_HEAD);
    if (k->file) cart_wr_bytes(&w, k->file + CART_IKU_HEAD, at - CART_IKU_HEAD);
    cart_wr_u32(&w, 0u);
    put_record(&w, by, word, n, state, told, old ? k->file + at + 4u : NULL, old ? size - 4u : 0u);
    const uint32_t now = (uint32_t)w.len - at;
    cart_wr_t s = cart_wr_init(to + at, 4u);
    cart_wr_u32(&s, now - 4u);
    if (k->file) cart_wr_bytes(&w, k->file + at + size, len - at - size);
    if (w.bad) {
        give(k, to);
        return CART_ERR_FAULT;
    }
    if (!old) ++k->records;
    const cart_iku_t h = {
        .records = k->records, .body = (uint32_t)(w.len - CART_IKU_HEAD),
        .crc = ikb_crc32(to + CART_IKU_HEAD, w.len - CART_IKU_HEAD)
    };
    cart_iku_encode(to, KIND, &h);
    let_go_of_file(k, to, (uint32_t)w.len);
    for (uint32_t i = 0u; i < k->words; ++i) {
        if (k->word[i].at > at) k->word[i].at += now - size;
    }
    if (!old) {
        const uint32_t hash = hash_of(word, n), i = place_of(k->word, k->words, hash + 1u);
        const uint32_t to_end = hash == UINT32_MAX ? k->words : i;
        memmove(&k->word[to_end + 1u], &k->word[to_end], (k->words - to_end) * sizeof(k->word[0]));
        k->word[to_end] = (rdr_word_t){hash, at};
        ++k->words;
    }
    (void)gather_phrases(k); /* there is room for one more than before */
    lock(k);
    k->unsaved = true;
    k->due = k->sys->now_us(k->sys->ctx) + LATER_US;
    unlock(k);
    ++k->rev;
    return CART_OK;
}
