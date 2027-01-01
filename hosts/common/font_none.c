/* This device has no outline font, so ui_lvgl is never given one. */
#include "cart_font.h"

void cart_font_metrics(const cart_font_t *font, uint16_t px, cart_font_metrics_t *out)
{
    (void)font;
    (void)px;
    *out = (cart_font_metrics_t){0};
}

bool cart_font_glyph(cart_font_t *font, uint16_t px, uint32_t codepoint, cart_glyph_t *out, uint8_t *dst, size_t cap)
{
    (void)font;
    (void)px;
    (void)codepoint;
    (void)out;
    (void)dst;
    (void)cap;
    return false;
}
