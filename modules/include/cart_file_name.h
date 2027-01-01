#ifndef CARTOS_FILE_NAME_H
#define CARTOS_FILE_NAME_H

/* Names of files: which can be shown, in what order, and what they end in. The
 * same for the service that lists them and the player that goes from one to the
 * next. */
#include "cart_abi_wire.h"

#define CART_NAME_BYTES_MAX 255u

static inline uint8_t cart_name_lower(uint8_t c) { return c >= 'A' && c <= 'Z' ? (uint8_t)(c + ('a' - 'A')) : c; }
static inline bool cart_name_digit(uint8_t c) { return c >= '0' && c <= '9'; }

/* "2 b" before "10 a", without regard to case. */
static inline int cart_name_compare(const uint8_t *a, const uint8_t *b)
{
    const uint8_t *const a0 = a, *const b0 = b;
    for (;;) {
        if (cart_name_digit(*a) && cart_name_digit(*b)) {
            while (*a == '0') ++a;
            while (*b == '0') ++b;
            size_t n = 0u, m = 0u;
            while (cart_name_digit(a[n])) ++n;
            while (cart_name_digit(b[m])) ++m;
            const int d = n != m ? (n < m ? -1 : 1) : memcmp(a, b, n);
            if (d != 0) return d;
            a += n;
            b += m;
            continue;
        }
        const uint8_t x = cart_name_lower(*a), y = cart_name_lower(*b);
        if (x != y) return x < y ? -1 : 1;
        if (x == 0u) return strcmp((const char *)a0, (const char *)b0);
        ++a;
        ++b;
    }
}

/* What can be shown at all. Computers leave things of their own on a card. */
static inline bool cart_name_ok(const char *name, size_t len)
{
    static const char windows[] = "System Volume Information";
    return len != 0u && len <= CART_NAME_BYTES_MAX && name[0] != '.' && name[0] != '$' &&
           !(len == sizeof(windows) - 1u && memcmp(name, windows, len) == 0) &&
           cart_utf8_valid((const uint8_t *)name, len);
}

/* types: endings in lower case with one space between, "" = any. */
static inline bool cart_name_is(const char *name, size_t len, const char *types, size_t types_len)
{
    size_t at = 0u;
    while (at < types_len) {
        size_t n = 0u;
        while (at + n < types_len && types[at + n] != ' ') ++n;
        bool same = len > n + 1u && name[len - n - 1u] == '.';
        for (size_t i = 0u; same && i < n; ++i) {
            same = cart_name_lower((uint8_t)name[len - n + i]) == (uint8_t)types[at + i];
        }
        if (same) return true;
        at += n + 1u;
    }
    return types_len == 0u;
}

#endif /* CARTOS_FILE_NAME_H */
