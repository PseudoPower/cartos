#ifndef CARTOS_PIXEL_FONT_H
#define CARTOS_PIXEL_FONT_H

/* A 12 pixel bitmap font for small screens, read from flash where it lies:
 * Latin and, but for 51 rare characters, GB 2312 in 192 KB. Glyphs of Fusion
 * Pixel Font, SIL Open Font License 1.1, see OFL.txt and LICENSES beside this
 * file. To make it again from fusion-pixel-12px-proportional-zh_hans.bdf of
 * release 2026.11.10:  tools/pixel_font.py FONT.bdf cart_pixel_12 */
#include "lvgl.h"

extern const lv_font_t cart_pixel_12;

#endif /* CARTOS_PIXEL_FONT_H */
