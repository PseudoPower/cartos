#ifndef CARTOS_FONT_H
#define CARTOS_FONT_H

/* One TrueType or OpenType file, or two, shared by everything that draws text. Glyphs are
 * copied out, so a caller never sees another thread's eviction. All functions
 * except create and destroy may be called from any thread. */
#include "cart_host.h"

typedef struct cart_font cart_font_t;

typedef struct {
    const uint8_t *data;  /* the file, mapped or in Flash, borrowed until destroy. Must be trusted:
                             the rasterizer does not check offsets inside it. */
    size_t         size;
    uint32_t       index; /* face within a collection */
    uint32_t       cache_bytes; /* glyph bitmaps kept, least recently used go first */
    const uint8_t *more;  /* a second file, for characters that the first lacks. May be NULL */
    size_t         more_size;
} cart_font_cfg_t;

typedef struct {
    int16_t ascent;  /* baseline to top, positive */
    int16_t descent; /* baseline to bottom, positive */
    int16_t line_height;
} cart_font_metrics_t;

typedef struct {
    uint16_t width; /* of the bitmap, which has no padding */
    uint16_t height;
    int16_t  left;  /* pen to first column */
    int16_t  top;   /* baseline to first row, positive upwards */
    int16_t  advance;
} cart_glyph_t;

/* sys brings its own lock, never the host's. CART_ERR_INVALID for a file that is
 * no usable font. */
cart_err_t cart_font_create(const cart_sys_hal_t *sys, const cart_font_cfg_t *cfg, cart_font_t **out);
void       cart_font_destroy(cart_font_t *font);
/* Upper bound of what the font will ever allocate, to be charged to SYSTEM once. */
size_t     cart_font_footprint(const cart_font_cfg_t *cfg);

void cart_font_metrics(const cart_font_t *font, uint16_t px, cart_font_metrics_t *out);
/* False when the font has no such character. Writes 8-bit coverage, 255 = ink,
 * if dst is given and cap >= width * height; false when it does not fit. */
bool cart_font_glyph(cart_font_t *font, uint16_t px, uint32_t codepoint, cart_glyph_t *out,
                     uint8_t *dst, size_t cap);
/* Width alone, for layout. Leaves the cache as it is. */
bool cart_font_advance(const cart_font_t *font, uint16_t px, uint32_t codepoint, int16_t *out);

#endif /* CARTOS_FONT_H */
