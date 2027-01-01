#include "rdr_priv.h"

#include <limits.h>
#include <string.h>

/* stb_image has no allocator context, so the budget of the decode under way
 * sits here. */
static _Thread_local rdr_budget_t *current;

static void *image_resize(void *p, size_t old, size_t n)
{
    void *q = rdr_budget_alloc(current, n);
    if (q && p) {
        memcpy(q, p, old < n ? old : n);
        rdr_budget_free(current, p);
    }
    return q;
}

#define STBI_MALLOC(n)                 rdr_budget_alloc(current, (n))
#define STBI_REALLOC_SIZED(p, old, n)  image_resize((p), (old), (n))
#define STBI_FREE(p)                   rdr_budget_free(current, (p))
#define STBI_NO_STDIO
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_GIF /* or GCC misses a function that is only declared */
#define STBI_NO_FAILURE_STRINGS
#define STBI_ASSERT(x)      ((void)0)
#define STBI_MAX_DIMENSIONS 8192
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* Grey over white paper, packed in place. */
static ikb_err_t decode(void *ctx, const ikb_image_info_t *info, const uint8_t *blob, size_t len,
                        uint16_t want_w, uint16_t want_h, rd_bitmap_t *out)
{
    (void)info;
    (void)want_w;
    (void)want_h;
    if (!blob || len == 0u || len > INT_MAX) return IKB_ERR_FORMAT;
    int w = 0, h = 0, channels = 0;
    current = (rdr_budget_t *)ctx;
    uint8_t *px = stbi_load_from_memory(blob, (int)len, &w, &h, &channels, 2);
    current = NULL;
    if (!px) return IKB_ERR_FORMAT;
    const size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0u; i < n; ++i) {
        const uint32_t grey = px[2u * i], alpha = px[2u * i + 1u];
        px[i] = (uint8_t)((grey * alpha + 255u * (255u - alpha) + 127u) / 255u);
    }
    *out = (rd_bitmap_t){.pixels = px, .width = (uint16_t)w, .height = (uint16_t)h, .stride = (uint16_t)w};
    return IKB_OK;
}

static void release(void *ctx, rd_bitmap_t *bmp)
{
    rdr_budget_free(ctx, bmp->pixels);
    bmp->pixels = NULL;
}

rd_image_decoder_t rdr_image_decoder(rdr_budget_t *budget)
{
    return (rd_image_decoder_t){.decode = decode, .release = release, .ctx = budget};
}
