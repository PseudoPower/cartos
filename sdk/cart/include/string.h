#ifndef CARTOS_GUEST_STRING_H
#define CARTOS_GUEST_STRING_H

/* What a .cart gets from <string.h>. Bare-metal compilers do not all bring one,
 * and every function applications may use has to come from sdk/cart/libc.c. */
#include <stddef.h>

void  *memcpy(void *restrict dst, const void *restrict src, size_t n);
void  *memmove(void *dst, const void *src, size_t n);
void  *memset(void *dst, int c, size_t n);
int    memcmp(const void *a, const void *b, size_t n);
void  *memchr(const void *s, int c, size_t n);
size_t strlen(const char *s);
int    strcmp(const char *a, const char *b);
int    strncmp(const char *a, const char *b, size_t n);

#endif /* CARTOS_GUEST_STRING_H */
