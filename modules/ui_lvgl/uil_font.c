#include "ui_lvgl_priv.h"

#include <string.h>

static bool glyph_dsc(const lv_font_t *lv, lv_font_glyph_dsc_t *out, uint32_t letter, uint32_t next)
{
    (void)next;
    const uil_font_t *f = (const uil_font_t *)lv->dsc;
    cart_glyph_t g;
    if (letter < 0x20u) { /* line feed and the like */
        memset(out, 0, sizeof(*out));
        out->format = LV_FONT_GLYPH_FORMAT_NONE;
        return true;
    }
    if (!cart_font_glyph(f->font, f->px, letter, &g, NULL, 0u)) return false;
    memset(out, 0, sizeof(*out));
    out->adv_w = g.advance > 0 ? (uint16_t)g.advance : 0u;
    out->box_w = g.width;
    out->box_h = g.height;
    out->ofs_x = g.left;
    out->ofs_y = (int16_t)(g.top - (int16_t)g.height);
    out->format = g.width != 0u ? LV_FONT_GLYPH_FORMAT_A8 : LV_FONT_GLYPH_FORMAT_NONE;
    out->gid.index = letter;
    return true;
}

static const void *glyph_bitmap(lv_font_glyph_dsc_t *d, lv_draw_buf_t *buf)
{
    const uil_font_t *f = (const uil_font_t *)d->resolved_font->dsc;
    cart_glyph_t g;
    if (!buf || buf->header.stride < d->box_w) return NULL;
    if (!cart_font_glyph(f->font, f->px, d->gid.index, &g, buf->data, buf->data_size)) return NULL;
    for (uint32_t y = g.height; buf->header.stride != g.width && y-- > 0u;) { /* spread out, last row first */
        memmove(buf->data + (size_t)y * buf->header.stride, buf->data + (size_t)y * g.width, g.width);
    }
    return buf;
}

void uil_font_init(uil_font_t *f, cart_font_t *font, uint16_t px, const lv_font_t *fallback)
{
    *f = (uil_font_t){.lv = *fallback, .font = font, .px = px};
    if (!font) return;
    cart_font_metrics_t m;
    cart_font_metrics(font, px, &m);
    /* Many CJK fonts declare less than their own Latin letters hang down. */
    const int32_t below = m.descent > px / 4 ? m.descent : px / 4;
    const int32_t height = m.ascent + below;
    f->lv = (lv_font_t){
        .get_glyph_dsc = glyph_dsc, .get_glyph_bitmap = glyph_bitmap,
        .line_height = m.line_height > height ? m.line_height : height, .base_line = below, .dsc = f, .fallback = fallback
    };
}
