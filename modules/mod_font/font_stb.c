/* The third-party implementation on its own, outside our frame limit. */
#include "font_stb.h"

static void *arena_alloc(size_t n, arena_t *a)
{
    n = (n + 15u) & ~(size_t)15u;
    if (!a || n > ARENA_BYTES - a->used) return NULL;
    void *p = a->base + a->used;
    a->used += n;
    return p;
}

#define STBTT_malloc(n, u) arena_alloc((n), (arena_t *)(u))
#define STBTT_free(p, u)   ((void)(p), (void)(u))
#define STBTT_assert(x)    ((void)0)
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
