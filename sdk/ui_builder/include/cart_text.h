#ifndef CARTOS_SDK_TEXT_H
#define CARTOS_SDK_TEXT_H

/* Puts short lines together without printf. What does not fit is left out at a
 * character boundary, so the result is always valid UTF-8.
 *
 *   char line[32];
 *   cart_text_t t = cart_text(line, sizeof(line));
 *   cart_text_add(&t, "第 ");
 *   cart_text_u32(&t, n); */
#include "cart_abi_wire.h"

typedef struct {
    char  *buf; /* always terminated */
    size_t cap;
    size_t len;
    bool   full;
} cart_text_t;

static inline cart_text_t cart_text(char *buf, size_t cap)
{
    buf[0] = '\0';
    return (cart_text_t){buf, cap, 0u, false};
}

static inline void cart_text_add(cart_text_t *t, const char *s)
{
    size_t n = strlen(s);
    if (t->full) return;
    if (n > t->cap - 1u - t->len) {
        n = t->cap - 1u - t->len;
        while (n != 0u && ((uint8_t)s[n] & 0xC0u) == 0x80u) --n;
        t->full = true;
    }
    memcpy(t->buf + t->len, s, n);
    t->len += n;
    t->buf[t->len] = '\0';
}

static inline void cart_text_u32(cart_text_t *t, uint32_t v)
{
    char digits[11] = {0}; /* all of it, or GCC warns about what is never read */
    size_t at = sizeof(digits) - 1u;
    do {
        digits[--at] = (char)('0' + (int)(v % 10u));
        v /= 10u;
    } while (v != 0u);
    cart_text_add(t, digits + at);
}

/* 3:07, 61:30 */
static inline void cart_text_time(cart_text_t *t, uint32_t ms)
{
    const uint32_t s = ms / 1000u;
    cart_text_u32(t, s / 60u);
    cart_text_add(t, s % 60u < 10u ? ":0" : ":");
    cart_text_u32(t, s % 60u);
}

#endif /* CARTOS_SDK_TEXT_H */
