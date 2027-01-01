/* Memory and string functions of a .cart. Each one works in words where it can:
 * the VM charges per instruction and takes unaligned words at the same price. */
#include "cart_guest.h"
#include <string.h>

/* start.S loads state_bytes and on_event from these offsets. */
_Static_assert(sizeof(void *) != 4u || offsetof(cart_app_entry_t, state_bytes) == 0u, "entry layout");
_Static_assert(sizeof(void *) != 4u || offsetof(cart_app_entry_t, on_event) == 4u, "entry layout");

typedef struct {
    uint32_t v;
} __attribute__((packed, may_alias)) word_t;

void *memcpy(void *restrict dst, const void *restrict src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (; n >= 16u; n -= 16u, d += 16, s += 16) {
        const uint32_t a = ((const word_t *)s)[0].v, b = ((const word_t *)s)[1].v;
        const uint32_t c = ((const word_t *)s)[2].v, e = ((const word_t *)s)[3].v;
        ((word_t *)d)[0].v = a;
        ((word_t *)d)[1].v = b;
        ((word_t *)d)[2].v = c;
        ((word_t *)d)[3].v = e;
    }
    for (; n >= 4u; n -= 4u, d += 4, s += 4) ((word_t *)d)->v = ((const word_t *)s)->v;
    for (; n > 0u; --n) *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if ((uintptr_t)d - (uintptr_t)s >= n) { /* dst is not inside src: forward is safe */
        for (; n >= 4u; n -= 4u, d += 4, s += 4) ((word_t *)d)->v = ((const word_t *)s)->v;
        for (; n > 0u; --n) *d++ = *s++;
        return dst;
    }
    for (; n >= 4u; n -= 4u) ((word_t *)(d + n - 4u))->v = ((const word_t *)(s + n - 4u))->v;
    for (; n > 0u; --n) d[n - 1u] = s[n - 1u];
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint32_t w = (uint32_t)(uint8_t)c * 0x01010101u;
    for (; n >= 16u; n -= 16u, d += 16) {
        ((word_t *)d)[0].v = w;
        ((word_t *)d)[1].v = w;
        ((word_t *)d)[2].v = w;
        ((word_t *)d)[3].v = w;
    }
    for (; n >= 4u; n -= 4u, d += 4) ((word_t *)d)->v = w;
    for (; n > 0u; --n) *d++ = (uint8_t)c;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *x = (const uint8_t *)a;
    const uint8_t *y = (const uint8_t *)b;
    for (; n >= 4u && ((const word_t *)x)->v == ((const word_t *)y)->v; n -= 4u, x += 4, y += 4) {}
    for (; n > 0u; --n, ++x, ++y) {
        if (*x != *y) return (int)*x - (int)*y;
    }
    return 0;
}

void *memchr(const void *s, int c, size_t n)
{
    const uint8_t *p = (const uint8_t *)s;
    for (; n > 0u; --n, ++p) {
        if (*p == (uint8_t)c) return (void *)(uintptr_t)p;
    }
    return NULL;
}

size_t strlen(const char *s)
{
    const char *p = s;
    while (*p) ++p;
    return (size_t)(p - s);
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) ++a, ++b;
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    for (; n > 0u && *a && *a == *b; --n) ++a, ++b;
    return n ? (int)(uint8_t)*a - (int)(uint8_t)*b : 0;
}
