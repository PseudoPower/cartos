#ifndef CARTOS_ABI_WIRE_H
#define CARTOS_ABI_WIRE_H

/* Little-endian fixed-width cursors for every v0.1 message. Bytes are moved one
 * at a time, so buffers need no alignment. A failed access latches `bad`, moves
 * nothing and makes every later access a no-op: check once, at the end. */
#include "cart_abi_types.h"
#include <string.h>

typedef struct {
    uint8_t *buf;
    size_t   cap;
    size_t   len;
    bool     bad;
} cart_wr_t;

typedef struct {
    const uint8_t *buf;
    size_t         len;
    size_t         pos;
    bool           bad;
} cart_rd_t;

static inline cart_wr_t cart_wr_init(uint8_t *buf, size_t cap)
{
    const cart_wr_t w = {buf, cap, 0u, !buf && cap != 0u};
    return w;
}

static inline uint8_t *cart_wr_take(cart_wr_t *w, size_t n)
{
    if (w->bad || n > w->cap - w->len) {
        w->bad = true;
        return NULL;
    }
    uint8_t *p = w->buf ? w->buf + w->len : NULL;
    w->len += n;
    return p;
}

static inline void cart_wr_u8(cart_wr_t *w, uint8_t v)
{
    uint8_t *p = cart_wr_take(w, 1u);
    if (p) p[0] = v;
}

static inline void cart_wr_u16(cart_wr_t *w, uint16_t v)
{
    uint8_t *p = cart_wr_take(w, 2u);
    if (!p) return;
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(v >> 8u);
}

static inline void cart_wr_u32(cart_wr_t *w, uint32_t v)
{
    uint8_t *p = cart_wr_take(w, 4u);
    if (!p) return;
    for (uint32_t i = 0u; i < 4u; ++i) p[i] = (uint8_t)((v >> (8u * i)) & 0xFFu);
}

static inline void cart_wr_i32(cart_wr_t *w, int32_t v) { cart_wr_u32(w, (uint32_t)v); }

static inline void cart_wr_bytes(cart_wr_t *w, const void *src, size_t n)
{
    if (n == 0u) return;
    if (!src) {
        w->bad = true;
        return;
    }
    uint8_t *p = cart_wr_take(w, n);
    if (p) memcpy(p, src, n);
}

static inline void cart_wr_zero(cart_wr_t *w, size_t n)
{
    if (n == 0u) return;
    uint8_t *p = cart_wr_take(w, n);
    if (p) memset(p, 0, n);
}

/* Strict UTF-8 without NUL: no overlong forms, surrogates or cut sequences, so
 * a consumer that steps by lead byte cannot run past the end. */
static inline bool cart_utf8_valid(const uint8_t *s, size_t n)
{
    size_t i = 0u;
    while (i < n) {
        const uint32_t c = s[i++];
        if (c == 0u) return false;
        if (c < 0x80u) continue;
        const uint32_t more = c >= 0xF0u ? 3u : c >= 0xE0u ? 2u : 1u;
        if (c < 0xC2u || c > 0xF4u || more > n - i) return false;
        uint32_t cp = c & (0x3Fu >> more);
        for (uint32_t k = 0u; k < more; ++k) {
            const uint32_t t = s[i++];
            if ((t & 0xC0u) != 0x80u) return false;
            cp = (cp << 6u) | (t & 0x3Fu);
        }
        if ((more == 2u && cp < 0x800u) || (more == 3u && (cp < 0x10000u || cp > 0x10FFFFu)) ||
            (cp >= 0xD800u && cp <= 0xDFFFu)) {
            return false;
        }
    }
    return true;
}

/* Fixed field: UTF-8 text, NUL, zero tail. Invalid UTF-8 or no room for NUL fails. */
static inline void cart_wr_str(cart_wr_t *w, const char *s, size_t field)
{
    const char *end = s ? (const char *)memchr(s, 0, field) : NULL;
    if (!end) {
        w->bad = true;
        return;
    }
    const size_t n = (size_t)(end - s);
    if (!cart_utf8_valid((const uint8_t *)s, n)) {
        w->bad = true;
        return;
    }
    cart_wr_bytes(w, s, n);
    cart_wr_zero(w, field - n);
}

static inline cart_rd_t cart_rd_init(const uint8_t *buf, size_t len)
{
    const cart_rd_t r = {buf, len, 0u, !buf && len != 0u};
    return r;
}

static inline const uint8_t *cart_rd_take(cart_rd_t *r, size_t n)
{
    if (r->bad || n > r->len - r->pos) {
        r->bad = true;
        return NULL;
    }
    const uint8_t *p = r->buf ? r->buf + r->pos : NULL;
    r->pos += n;
    return p;
}

static inline uint8_t cart_rd_u8(cart_rd_t *r)
{
    const uint8_t *p = cart_rd_take(r, 1u);
    return p ? p[0] : (uint8_t)0u;
}

static inline uint16_t cart_rd_u16(cart_rd_t *r)
{
    const uint8_t *p = cart_rd_take(r, 2u);
    return p ? (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8u)) : (uint16_t)0u;
}

static inline uint32_t cart_rd_u32(cart_rd_t *r)
{
    const uint8_t *p = cart_rd_take(r, 4u);
    if (!p) return 0u;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8u) | ((uint32_t)p[2] << 16u) |
           ((uint32_t)p[3] << 24u);
}

static inline int32_t cart_rd_i32(cart_rd_t *r)
{
    const uint32_t v = cart_rd_u32(r);
    int32_t out;
    memcpy(&out, &v, sizeof(out));
    return out;
}

static inline void cart_rd_bytes(cart_rd_t *r, void *dst, size_t n)
{
    if (n == 0u) return;
    if (!dst) {
        r->bad = true;
        return;
    }
    const uint8_t *p = cart_rd_take(r, n);
    if (p) memcpy(dst, p, n);
}

/* Reserved fields and padding must be zero. */
static inline void cart_rd_zero(cart_rd_t *r, size_t n)
{
    const uint8_t *p = cart_rd_take(r, n);
    if (!p) return;
    for (size_t i = 0u; i < n; ++i) {
        if (p[i] != 0u) r->bad = true;
    }
}

/* Counterpart of cart_wr_str: requires valid UTF-8, a NUL, and a zero tail. */
static inline void cart_rd_str(cart_rd_t *r, char *dst, size_t field)
{
    if (!dst) {
        r->bad = true;
        return;
    }
    const uint8_t *p = cart_rd_take(r, field);
    if (!p) return;
    const uint8_t *end = (const uint8_t *)memchr(p, 0, field);
    if (!end || !cart_utf8_valid(p, (size_t)(end - p))) {
        r->bad = true;
        return;
    }
    for (size_t i = (size_t)(end - p); i < field; ++i) {
        if (p[i] != 0u) {
            r->bad = true;
            return;
        }
    }
    memcpy(dst, p, field);
}

static inline bool cart_rd_done(const cart_rd_t *r) { return !r->bad && r->pos == r->len; }

#endif /* CARTOS_ABI_WIRE_H */
