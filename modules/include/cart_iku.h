#ifndef CARTOS_IKU_H
#define CARTOS_IKU_H

/* What the files that InkBook keeps beside a book have in common, little endian;
 * docs/companion-formats.md there, sections 3 and 4:
 *
 *   "IKU1" version:u16 kind:u16 flags:u32 records:u32 body_size:u32 body_crc32:u32
 *   book:u64                                                                  32 B
 *   records, each size:u32 and that many bytes of fields, tag:u16 len:u16 value */
#include "cart_abi_wire.h"

#define CART_IKU_HEAD    32u
#define CART_IKU_VERSION 1u

enum { CART_IKU_PLACE = 1, CART_IKU_NOTES = 2, CART_IKU_THOUGHTS = 3, CART_IKU_WORDS = 4 };

typedef struct {
    uint32_t records;
    uint32_t body; /* bytes after the head, and their sum */
    uint32_t crc;
    uint64_t book;
} cart_iku_t;

/* FNV-1a, never 0. h: 0, or what came before. */
static inline uint64_t cart_iku_hash(uint64_t h, const void *data, size_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    if (h == 0u) h = 14695981039346656037u;
    for (size_t i = 0u; i < n; ++i) h = (h ^ p[i]) * 1099511628211u;
    return h != 0u ? h : 1u;
}

static inline void cart_iku_u64(cart_wr_t *w, uint64_t v)
{
    cart_wr_u32(w, (uint32_t)v);
    cart_wr_u32(w, (uint32_t)(v >> 32));
}

static inline void cart_iku_encode(uint8_t out[CART_IKU_HEAD], uint32_t kind, const cart_iku_t *h)
{
    cart_wr_t w = cart_wr_init(out, CART_IKU_HEAD);
    cart_wr_bytes(&w, "IKU1", 4u);
    cart_wr_u16(&w, CART_IKU_VERSION);
    cart_wr_u16(&w, (uint16_t)kind);
    cart_wr_u32(&w, 0u);
    cart_wr_u32(&w, h->records);
    cart_wr_u32(&w, h->body);
    cart_wr_u32(&w, h->crc);
    cart_iku_u64(&w, h->book);
}

/* For out->book and a file of this size. CART_ERR_VERSION for what a later version
 * has written, NOT_FOUND for anything else that is not right. */
static inline cart_err_t cart_iku_decode(const uint8_t in[CART_IKU_HEAD], uint32_t kind, uint64_t size, cart_iku_t *out)
{
    cart_rd_t r = cart_rd_init(in, CART_IKU_HEAD);
    const uint8_t *m = cart_rd_take(&r, 4u);
    const uint32_t version = cart_rd_u16(&r), what = cart_rd_u16(&r), flags = cart_rd_u32(&r);
    const uint64_t book = out->book;
    out->records = cart_rd_u32(&r);
    out->body = cart_rd_u32(&r);
    out->crc = cart_rd_u32(&r);
    const uint64_t low = cart_rd_u32(&r), high = cart_rd_u32(&r);
    if (memcmp(m, "IKU1", 4u) != 0) return CART_ERR_NOT_FOUND;
    if (version > CART_IKU_VERSION || flags >> 16 != 0u) return CART_ERR_VERSION;
    const bool right = version == CART_IKU_VERSION && what == kind && out->body == size - CART_IKU_HEAD &&
                       (high << 32 | low) == book;
    return right ? CART_OK : CART_ERR_NOT_FOUND;
}

/* The next field of a record. False at the end, or when it does not fit. */
static inline bool cart_iku_field(cart_rd_t *r, uint32_t *tag, cart_rd_t *value)
{
    if (r->bad || r->pos == r->len) return false;
    *tag = cart_rd_u16(r);
    const uint32_t len = cart_rd_u16(r);
    const uint8_t *at = cart_rd_take(r, len);
    *value = cart_rd_init(at, len);
    return !r->bad;
}

#endif /* CARTOS_IKU_H */
