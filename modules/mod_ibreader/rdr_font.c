#include "rdr_priv.h"

#include <string.h>

static int16_t measure(void *ctx, uint32_t cp)
{
    const rdr_face_t *face = (const rdr_face_t *)ctx;
    rdr_font_t *f = face->owner;
    const uint16_t px = face->face.size_px;
    const uint32_t h = (cp * 2654435761u) ^ (px * 40503u);
    const uint32_t slot = (h ^ (h >> 15)) % RDR_ADVANCES;
    if (f->advance[slot].px == px && f->advance[slot].codepoint == cp) return f->advance[slot].advance;
    int16_t advance = 0;
    if (!cart_font_advance(f->font, px, cp, &advance)) advance = rd_builtin_measure_at_size(cp, px);
    f->advance[slot].codepoint = cp;
    f->advance[slot].px = px;
    f->advance[slot].advance = advance;
    return advance;
}

static bool get_glyph(void *ctx, uint32_t cp, rd_glyph_t *out)
{
    const rdr_face_t *face = (const rdr_face_t *)ctx;
    rdr_font_t *f = face->owner;
    cart_glyph_t g;
    if (!cart_font_glyph(f->font, face->face.size_px, cp, &g, f->glyph, sizeof(f->glyph))) {
        const int16_t advance = measure(ctx, cp);
        if (!rd_builtin_render_glyph_at_size(cp, face->face.size_px, f->glyph, sizeof(f->glyph), out)) {
            return false;
        }
        out->advance = advance;
        return true;
    }
    /* As much as the interface does: whatever is touched is ink. */
    for (size_t i = 0u; f->two_tone && i < (size_t)g.width * g.height; ++i) f->glyph[i] = f->glyph[i] > 15u ? 255u : 0u;
    *out = (rd_glyph_t){
        .bitmap = f->glyph, .width = g.width, .height = g.height, .stride = g.width,
        .bearing_x = g.left, .bearing_y = g.top, .advance = g.advance, .is_a8 = 1u
    };
    return true;
}

static const rd_face_t *resolve(void *ctx, const rd_text_style_t *style)
{
    rdr_font_t *f = (rdr_font_t *)ctx;
    uint16_t px = style && style->size_px != 0u ? style->size_px : 24u;
    if (px < 8u) px = 8u;
    for (uint32_t i = 0u; i < RDR_FACES; ++i) {
        if (f->face[i].face.size_px == px) return &f->face[i].face;
    }
    rdr_face_t *face = &f->face[f->next];
    f->next = (f->next + 1u) % RDR_FACES;
    cart_font_metrics_t m;
    cart_font_metrics(f->font, px, &m);
    face->owner = f;
    face->face = (rd_face_t){
        .size_px = px, .line_height = m.line_height, .ascent = m.ascent, .em_width = (int16_t)px,
        .measure_advance = measure, .get_glyph = get_glyph, .ctx = face
    };
    const int16_t em = measure(face, 0x4E2Du);
    if (em > 0) face->face.em_width = em;
    return &face->face;
}

void rdr_font_init(rdr_font_t *f, cart_font_t *font, bool two_tone, rd_font_t *out)
{
    memset(f, 0, sizeof(*f));
    f->font = font;
    f->two_tone = two_tone;
    *out = (rd_font_t){.resolve = resolve, .ctx = f};
}
