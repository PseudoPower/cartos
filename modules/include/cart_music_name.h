#ifndef CARTOS_MUSIC_NAME_H
#define CARTOS_MUSIC_NAME_H

/* Which files are music and in what order, the same for the library, which shows
 * them, and the player, which goes from one to the next. */
#include "cart_abi_wire.h"

#define CART_MUSIC_NAME_MAX 255u

static inline uint8_t cart_music_lower(uint8_t c) { return c >= 'A' && c <= 'Z' ? (uint8_t)(c + ('a' - 'A')) : c; }
static inline bool cart_music_digit(uint8_t c) { return c >= '0' && c <= '9'; }

/* "2 b" before "10 a", without regard to case. */
static inline int cart_music_compare(const uint8_t *a, const uint8_t *b)
{
    const uint8_t *const a0 = a, *const b0 = b;
    for (;;) {
        if (cart_music_digit(*a) && cart_music_digit(*b)) {
            while (*a == '0') ++a;
            while (*b == '0') ++b;
            size_t n = 0u, m = 0u;
            while (cart_music_digit(a[n])) ++n;
            while (cart_music_digit(b[m])) ++m;
            const int d = n != m ? (n < m ? -1 : 1) : memcmp(a, b, n);
            if (d != 0) return d;
            a += n;
            b += m;
            continue;
        }
        const uint8_t x = cart_music_lower(*a), y = cart_music_lower(*b);
        if (x != y) return x < y ? -1 : 1;
        if (x == 0u) return strcmp((const char *)a0, (const char *)b0);
        ++a;
        ++b;
    }
}

/* What can be shown at all. */
static inline bool cart_music_name_ok(const char *name, size_t len)
{
    return len != 0u && len <= CART_MUSIC_NAME_MAX && name[0] != '.' && cart_utf8_valid((const uint8_t *)name, len);
}

static inline bool cart_is_music(const char *name, size_t len)
{
    if (len <= 4u) return false;
    char end[5] = {0};
    for (size_t i = 0u; i < 4u; ++i) end[i] = (char)cart_music_lower((uint8_t)name[len - 4u + i]);
    return strcmp(end, ".mp3") == 0 || strcmp(end, ".wav") == 0;
}

#endif /* CARTOS_MUSIC_NAME_H */
