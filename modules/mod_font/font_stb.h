#ifndef CARTOS_FONT_STB_H
#define CARTOS_FONT_STB_H

/* stb_truetype allocates only while it loads one glyph. A bump arena that is
 * emptied afterwards bounds it; running out means the glyph is missing. */
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t *base;
    size_t   used;
} arena_t;

#define ARENA_BYTES (256u * 1024u)

#include "stb_truetype.h"

#endif /* CARTOS_FONT_STB_H */
