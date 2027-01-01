/* sdk/cart/libc.c, compiled for the host under other names, against the real one. */
#include "cart_guest.h"

#include <string.h>

#undef NDEBUG
#include <assert.h>

void  *g_memcpy(void *restrict dst, const void *restrict src, size_t n);
void  *g_memmove(void *dst, const void *src, size_t n);
void  *g_memset(void *dst, int c, size_t n);
int    g_memcmp(const void *a, const void *b, size_t n);
void  *g_memchr(const void *s, int c, size_t n);
size_t g_strlen(const char *s);
int    g_strcmp(const char *a, const char *b);
int    g_strncmp(const char *a, const char *b, size_t n);

static int sign(int v) { return (v > 0) - (v < 0); }

int main(void)
{
    enum { SIZE = 96 };
    static uint8_t a[SIZE], b[SIZE], from[SIZE];
    for (size_t i = 0u; i < SIZE; ++i) from[i] = (uint8_t)(i * 37u + 11u);

    for (size_t n = 0u; n <= 40u; ++n) {
        for (size_t at = 0u; at < 40u; ++at) {
            for (size_t to = 20u; to < 24u; ++to) {
                memcpy(a, from, SIZE);
                memcpy(b, from, SIZE);
                assert(g_memmove(a + to, a + at, n) == a + to);
                memmove(b + to, b + at, n);
                assert(memcmp(a, b, SIZE) == 0);
                assert(g_memcpy(a + to, from + at, n) == a + to);
                memcpy(b + to, from + at, n);
                assert(memcmp(a, b, SIZE) == 0);
            }
            assert(g_memset(a + at, 0x1A5, n) == a + at); /* only the low byte counts */
            memset(b + at, 0xA5, n);
            assert(memcmp(a, b, SIZE) == 0);

            memcpy(a, from, SIZE);
            memcpy(b, from, SIZE);
            b[at] ^= 0x80u; /* unsigned comparison */
            for (size_t start = 0u; start < 4u; ++start) {
                assert(sign(g_memcmp(a + start, b + start, n)) == sign(memcmp(a + start, b + start, n)));
            }
            assert(g_memchr(a, a[at], n) == memchr(a, a[at], n));
        }
    }

    static const char *const words[] = {"", "a", "ab", "abc", "abd", "b", "\x80", "a\xFFz", "ab\0c"};
    const size_t count = sizeof(words) / sizeof(words[0]);
    for (size_t i = 0u; i < count; ++i) {
        assert(g_strlen(words[i]) == strlen(words[i]));
        for (size_t j = 0u; j < count; ++j) {
            assert(sign(g_strcmp(words[i], words[j])) == sign(strcmp(words[i], words[j])));
            for (size_t n = 0u; n < 5u; ++n) {
                assert(sign(g_strncmp(words[i], words[j], n)) == sign(strncmp(words[i], words[j], n)));
            }
        }
    }
    return 0;
}
