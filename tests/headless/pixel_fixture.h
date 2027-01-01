#ifndef CARTOS_PIXEL_FIXTURE_H
#define CARTOS_PIXEL_FIXTURE_H

/* T16: two raw rows, stride 3, shared by I1 (width 9) and I4 (width 3). The
 * bits past the width are deliberately dirty. M3 draws the same bytes. */
#include "cart_host.h"

#define FIXTURE_STRIDE 3u
#define FIXTURE_HEIGHT 2u
#define FIXTURE_BYTES  (FIXTURE_STRIDE * FIXTURE_HEIGHT)

static const uint8_t fixture_rows[FIXTURE_BYTES] = {0x0F, 0xA5, 0xCC, 0xF0, 0x5A, 0xDD};
static const char *const fixture_i1[FIXTURE_HEIGHT] = {"000011111", "111100000"};
static const char *const fixture_i4[FIXTURE_HEIGHT] = {"0FA", "F05"};

static inline uint16_t fixture_width(cart_pixel_fmt_t fmt) { return fmt == CART_PIX_I1 ? 9u : 3u; }

/* Reference reader for the raw-row contract, as one hex digit. */
static inline char fixture_pixel(const cart_surface_desc_t *s, uint32_t x, uint32_t y)
{
    const uint8_t *row = s->pixels + (size_t)y * s->stride;
    const uint32_t v = s->fmt == CART_PIX_I1 ? ((uint32_t)row[x / 8u] >> (7u - x % 8u)) & 1u
                                             : ((uint32_t)row[x / 2u] >> (x % 2u ? 0u : 4u)) & 15u;
    return "0123456789ABCDEF"[v];
}

static inline bool fixture_matches(const cart_surface_desc_t *s)
{
    if (!cart_surface_valid(s) || s->width != fixture_width(s->fmt) || s->height != FIXTURE_HEIGHT) {
        return false;
    }
    for (uint32_t y = 0u; y < s->height; ++y) {
        for (uint32_t x = 0u; x < s->width; ++x) {
            const char want = s->fmt == CART_PIX_I1 ? fixture_i1[y][x] : fixture_i4[y][x];
            if (fixture_pixel(s, x, y) != want) return false;
        }
    }
    return true;
}

#endif
