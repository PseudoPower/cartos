#include "rdr_priv.h"

#include "ikb/ikb_codec.h"

#include <string.h>

/* Everything about how a place is kept and found again is in this file: the .ikp
 * of InkBook, docs/companion-formats.md there, sections 2 to 5. One for each book,
 * little endian, its name the 16 hex digits of the book:
 *
 *   "IKU1" version:u16 kind:u16 flags:u32 records:u32 body_size:u32 body_crc32:u32
 *   book:u64                                                                  32 B
 *   size:u32 and that many bytes of fields, each tag:u16 len:u16 value
 *
 * Of two fields with one tag the first counts. Unknown ones are passed over. */
#define DIR      "cartos/user/"
#define ENDING   16u /* of the name, where it starts */
#define PATH     RDR_USER_PATH
#define VERSION  1u
#define KIND     1u /* progress */
#define HEAD     RDR_IKU_HEAD

enum { P_POSITION = 1, P_STATE = 2, P_UPDATED = 3, P_SEQUENCE = 4, P_DEVICE = 5 };
enum { A_UID = 1, A_CHAPTER = 2, A_OFFSET = 3, A_SIZE = 4, A_CRC = 5, A_PARTS = 6, A_QUOTE = 7 };

static const char magic[4] = {'I', 'K', 'U', '1'};

_Static_assert(RDR_USER_PATH == sizeof(DIR) + ENDING + 4u, "the longest name");

size_t rdr_user_path(uint64_t book, const char *ending, char path[RDR_USER_PATH])
{
    memcpy(path, DIR, sizeof(DIR) - 1u);
    char *name = path + sizeof(DIR) - 1u;
    rdr_key_text(book, name);
    memcpy(name + ENDING, ending, 5u);
    return sizeof(DIR) - 1u + ENDING + 4u;
}

/* ---- Writing ---- */

static void put64(cart_wr_t *w, uint64_t v)
{
    cart_wr_u32(w, (uint32_t)v);
    cart_wr_u32(w, (uint32_t)(v >> 32));
}

static void put_tag(cart_wr_t *w, uint32_t tag, size_t len)
{
    cart_wr_u16(w, (uint16_t)tag);
    cart_wr_u16(w, (uint16_t)len);
}

static void put_field(cart_wr_t *w, uint32_t tag, uint32_t v)
{
    put_tag(w, tag, 4u);
    cart_wr_u32(w, v);
}

void rdr_anchor_encode(cart_wr_t *w, const rdr_anchor_t *a)
{
    put_field(w, A_UID, a->uid);
    put_field(w, A_CHAPTER, a->chapter);
    put_field(w, A_OFFSET, a->offset);
    put_field(w, A_SIZE, a->text_size);
    put_field(w, A_CRC, a->text_crc);
    put_field(w, A_PARTS, a->parts);
    if (a->quote_len == 0u) return;
    put_tag(w, A_QUOTE, a->quote_len);
    cart_wr_bytes(w, a->quote, a->quote_len);
}

void rdr_iku_encode(uint8_t out[RDR_IKU_HEAD], uint32_t kind, const rdr_iku_t *h)
{
    cart_wr_t w = cart_wr_init(out, HEAD);
    cart_wr_bytes(&w, magic, sizeof(magic));
    cart_wr_u16(&w, VERSION);
    cart_wr_u16(&w, (uint16_t)kind);
    cart_wr_u32(&w, 0u);
    cart_wr_u32(&w, h->records);
    cart_wr_u32(&w, h->body);
    cart_wr_u32(&w, h->crc);
    put64(&w, h->book);
}

size_t rdr_place_encode(uint8_t buf[RDR_PLACE_FILE], const rdr_progress_t *p, const rdr_writer_t *by)
{
    static const uint8_t nobody[sizeof(by->device)] = {0};
    const rdr_anchor_t *a = &p->at;
    cart_wr_t w = cart_wr_init(buf + HEAD + 4u, RDR_PLACE_FILE - HEAD - 4u);
    put_tag(&w, P_POSITION, 6u * 8u + (a->quote_len != 0u ? 4u + a->quote_len : 0u));
    rdr_anchor_encode(&w, a);
    put_tag(&w, P_STATE, 1u);
    cart_wr_u8(&w, p->finished ? 1u : 0u);
    put_tag(&w, P_UPDATED, 8u);
    put64(&w, by->now);
    put_field(&w, P_SEQUENCE, p->sequence);
    if (memcmp(by->device, nobody, sizeof(nobody)) != 0) {
        put_tag(&w, P_DEVICE, sizeof(by->device));
        cart_wr_bytes(&w, by->device, sizeof(by->device));
    }
    const size_t body = w.len + 4u;
    cart_wr_t size = cart_wr_init(buf + HEAD, 4u);
    cart_wr_u32(&size, (uint32_t)w.len);
    const rdr_iku_t head = {.records = 1u, .body = (uint32_t)body, .crc = ikb_crc32(buf + HEAD, body), .book = p->book};
    rdr_iku_encode(buf, KIND, &head);
    return w.bad ? 0u : HEAD + body;
}

cart_err_t rdr_place_save(const cart_store_api_t *store, uint64_t book, const uint8_t *buf, size_t n)
{
    char path[PATH];
    void *file = NULL;
    cart_err_t err = store->create(store->ctx, path, rdr_user_path(book, ".tmp", path), &file);
    if (err != CART_OK) return err;
    err = store->write_at(store->ctx, file, 0u, buf, n);
    const size_t len = rdr_user_path(book, ".ikp", path);
    const cart_err_t end = store->finish(store->ctx, file, err == CART_OK ? path : NULL, err == CART_OK ? len : 0u);
    return err != CART_OK ? err : end;
}

/* ---- Reading ---- */

bool rdr_next_field(cart_rd_t *r, uint32_t *tag, cart_rd_t *value)
{
    if (r->bad || r->pos == r->len) return false;
    *tag = cart_rd_u16(r);
    const uint32_t len = cart_rd_u16(r);
    const uint8_t *at = cart_rd_take(r, len);
    *value = cart_rd_init(at, len);
    return !r->bad;
}

bool rdr_anchor_decode(cart_rd_t r, rdr_anchor_t *a)
{
    cart_rd_t v;
    uint32_t tag, seen = 0u;
    while (rdr_next_field(&r, &tag, &v)) {
        if (tag == 0u || tag > A_QUOTE || (seen & 1u << tag) != 0u) continue;
        seen |= 1u << tag;
        if (tag == A_QUOTE) {
            if (v.len > sizeof(a->quote)) return false;
            a->quote_len = (uint8_t)v.len;
            cart_rd_bytes(&v, a->quote, v.len);
            continue;
        }
        *(tag == A_UID ? &a->uid : tag == A_CHAPTER ? &a->chapter : tag == A_OFFSET ? &a->offset
          : tag == A_SIZE ? &a->text_size : tag == A_CRC ? &a->text_crc : &a->parts) = cart_rd_u32(&v);
        if (!cart_rd_done(&v)) return false;
    }
    const uint32_t must = 1u << A_CHAPTER | 1u << A_OFFSET;
    return !r.bad && (seen & must) == must && a->parts <= CART_READER_PARTS;
}

static bool decode_record(const uint8_t *at, uint32_t len, rdr_progress_t *out)
{
    cart_rd_t r = cart_rd_init(at, len), v;
    uint32_t tag, seen = 0u;
    while (rdr_next_field(&r, &tag, &v)) {
        if (tag == 0u || tag > P_DEVICE || (seen & 1u << tag) != 0u) continue;
        seen |= 1u << tag;
        if (tag == P_POSITION) {
            if (!rdr_anchor_decode(v, &out->at)) return false;
            continue;
        }
        if (tag == P_STATE) out->finished = cart_rd_u8(&v) == 1u;
        else if (tag == P_SEQUENCE) out->sequence = cart_rd_u32(&v);
        else continue;
        if (!cart_rd_done(&v)) return false;
    }
    return !r.bad && (seen & 1u << P_POSITION) != 0u;
}

cart_err_t rdr_iku_decode(const uint8_t in[RDR_IKU_HEAD], uint32_t kind, uint64_t size, rdr_iku_t *out)
{
    cart_rd_t r = cart_rd_init(in, HEAD);
    const uint8_t *m = cart_rd_take(&r, sizeof(magic));
    const uint32_t version = cart_rd_u16(&r), what = cart_rd_u16(&r), flags = cart_rd_u32(&r);
    const uint64_t book = out->book;
    out->records = cart_rd_u32(&r);
    out->body = cart_rd_u32(&r);
    out->crc = cart_rd_u32(&r);
    const uint64_t low = cart_rd_u32(&r), high = cart_rd_u32(&r);
    if (memcmp(m, magic, sizeof(magic)) != 0) return CART_ERR_NOT_FOUND;
    if (version > VERSION || flags >> 16 != 0u) return CART_ERR_VERSION;
    const bool right = version == VERSION && what == kind && out->body == size - HEAD && (high << 32 | low) == book;
    return right ? CART_OK : CART_ERR_NOT_FOUND;
}

static cart_err_t decode(const uint8_t *buf, uint64_t size, uint64_t book, rdr_progress_t *out)
{
    rdr_iku_t h = {.book = book};
    const cart_err_t err = rdr_iku_decode(buf, KIND, size, &h);
    if (err != CART_OK) return err;
    if (h.records == 0u) return CART_ERR_NOT_FOUND;
    if (size > RDR_PLACE_FILE) return CART_ERR_VERSION; /* more fields than there is room for */
    if (ikb_crc32(buf + HEAD, h.body) != h.crc) return CART_ERR_NOT_FOUND;
    cart_rd_t r = cart_rd_init(buf + HEAD, h.body);
    const uint32_t len = cart_rd_u32(&r);
    const uint8_t *at = cart_rd_take(&r, len);
    *out = (rdr_progress_t){.book = book};
    return !r.bad && decode_record(at, len, out) ? CART_OK : CART_ERR_NOT_FOUND;
}

cart_err_t rdr_place_load(const cart_file_api_t *files, uint64_t book, uint8_t buf[RDR_PLACE_FILE], rdr_progress_t *out)
{
    char path[PATH];
    void *file = NULL;
    uint64_t size = 0u;
    cart_err_t err = files->open(files->ctx, path, rdr_user_path(book, ".ikp", path), &file, &size);
    if (err != CART_OK) return err;
    if (size < HEAD) err = CART_ERR_NOT_FOUND;
    else err = files->read_at(files->ctx, file, 0u, buf, size < RDR_PLACE_FILE ? (size_t)size : RDR_PLACE_FILE);
    files->close(files->ctx, file);
    return err == CART_OK ? decode(buf, size, book, out) : err;
}

/* ---- Places in the text ---- */

void rdr_anchor_set(rdr_anchor_t *a, const char *text, uint32_t size, uint32_t offset)
{
    uint32_t n = offset < size ? size - offset : 0u;
    if (n > sizeof(a->quote)) {
        n = sizeof(a->quote);
        while (n > 0u && ((uint8_t)text[offset + n] & 0xC0u) == 0x80u) --n; /* whole characters */
    }
    a->offset = offset;
    a->quote_len = (uint8_t)n;
    if (n != 0u) memcpy(a->quote, text + offset, n);
}

/* The copy of the quote nearest to where it was. */
bool rdr_anchor_find(const rdr_anchor_t *a, const char *text, uint32_t size, uint32_t near, uint32_t *out)
{
    const uint32_t n = a->quote_len;
    bool found = false;
    uint32_t best = 0u;
    for (uint32_t i = 0u; n != 0u && n <= size && i <= size - n; ++i) {
        const char *p = (const char *)memchr(text + i, a->quote[0], size - n - i + 1u);
        if (!p) break;
        i = (uint32_t)(p - text);
        if (memcmp(p, a->quote, n) != 0) continue;
        const uint32_t away = i > near ? i - near : near - i;
        if (found && away >= best) break; /* they only get further away */
        found = true;
        best = away;
        *out = i;
    }
    return found;
}
