#include "cart_font.h"
#include "font_stb.h"

#include <math.h>
#include <string.h>

#define SETS 128u
#define WAYS 4u

typedef struct {
    uint32_t     codepoint;
    uint16_t     px;       /* 0 = empty */
    bool         has_bitmap;
    uint32_t     used_at;
    cart_glyph_t glyph;
    uint8_t     *bitmap;   /* NULL if blank or not rendered yet */
} entry_t;

struct cart_font {
    cart_sys_hal_t sys;
    stbtt_fontinfo info[2];
    uint32_t       files;
    arena_t        arena;
    int            ascent, descent, line_gap;
    uint32_t       cache_limit;
    uint32_t       cache_used;
    uint32_t       clock;
    entry_t        cache[SETS][WAYS];
};

size_t cart_font_footprint(const cart_font_cfg_t *cfg)
{
    return sizeof(cart_font_t) + ARENA_BYTES + cfg->cache_bytes;
}

cart_err_t cart_font_create(const cart_sys_hal_t *sys, const cart_font_cfg_t *cfg, cart_font_t **out)
{
    if (!sys || !cfg || !cfg->data || cfg->size < 32u || !out) return CART_ERR_INVALID;
    cart_font_t *f = (cart_font_t *)sys->alloc_fn(sys->ctx, sizeof(*f));
    if (!f) return CART_ERR_NOMEM;
    memset(f, 0, sizeof(*f));
    f->sys = *sys;
    f->cache_limit = cfg->cache_bytes;
    f->arena.base = (uint8_t *)sys->alloc_fn(sys->ctx, ARENA_BYTES);
    cart_err_t err = f->arena.base ? CART_OK : CART_ERR_NOMEM;
    if (err == CART_OK) {
        const int offset = stbtt_GetFontOffsetForIndex(cfg->data, (int)cfg->index);
        if (offset < 0 || !stbtt_InitFont(&f->info[0], cfg->data, offset)) err = CART_ERR_INVALID;
    }
    f->files = 1u;
    if (err == CART_OK && cfg->more) {
        const int offset = cfg->more_size < 32u ? -1 : stbtt_GetFontOffsetForIndex(cfg->more, 0);
        if (offset < 0 || !stbtt_InitFont(&f->info[1], cfg->more, offset)) err = CART_ERR_INVALID;
        f->files = 2u;
    }
    if (err != CART_OK) {
        cart_font_destroy(f);
        return err;
    }
    f->info[0].userdata = f->info[1].userdata = &f->arena;
    stbtt_GetFontVMetrics(&f->info[0], &f->ascent, &f->descent, &f->line_gap);
    *out = f;
    return CART_OK;
}

void cart_font_destroy(cart_font_t *f)
{
    if (!f) return;
    for (uint32_t i = 0u; i < SETS * WAYS; ++i) f->sys.free_fn(f->sys.ctx, f->cache[i / WAYS][i % WAYS].bitmap);
    f->sys.free_fn(f->sys.ctx, f->arena.base);
    f->sys.free_fn(f->sys.ctx, f);
}

static float scale_of(const stbtt_fontinfo *info, uint16_t px)
{
    return stbtt_ScaleForMappingEmToPixels(info, (float)px);
}

/* The file that has the character and its glyph there, 0 if none does. */
static const stbtt_fontinfo *find(const cart_font_t *f, uint32_t cp, int *glyph)
{
    uint32_t i = 0u;
    while ((*glyph = stbtt_FindGlyphIndex(&f->info[i], (int)cp)) == 0 && i + 1u < f->files) ++i;
    return &f->info[i];
}

void cart_font_metrics(const cart_font_t *f, uint16_t px, cart_font_metrics_t *out)
{
    const float s = scale_of(&f->info[0], px);
    out->ascent = (int16_t)ceilf((float)f->ascent * s);
    out->descent = (int16_t)ceilf((float)-f->descent * s);
    const int gap = f->line_gap > 0 ? (int)floorf((float)f->line_gap * s + 0.5f) : 0;
    const int height = out->ascent + out->descent + gap;
    out->line_height = (int16_t)(height > px ? height : px);
}

static void drop_bitmap(cart_font_t *f, entry_t *e)
{
    if (!e->bitmap) return;
    f->sys.free_fn(f->sys.ctx, e->bitmap);
    f->cache_used -= (uint32_t)e->glyph.width * e->glyph.height;
    e->bitmap = NULL;
    e->has_bitmap = false;
}

/* The entry for a character, measured. NULL if the font lacks it. */
static entry_t *look_up(cart_font_t *f, uint16_t px, uint32_t cp)
{
    uint32_t h = (cp * 2654435761u) ^ ((uint32_t)px * 40503u);
    h ^= h >> 15;
    entry_t *set = f->cache[h % SETS];
    entry_t *e = &set[0];
    for (uint32_t i = 0u; i < WAYS; ++i) {
        if (set[i].px == px && set[i].codepoint == cp) {
            set[i].used_at = ++f->clock;
            return &set[i];
        }
        if (set[i].used_at < e->used_at) e = &set[i];
    }
    int g;
    const stbtt_fontinfo *info = find(f, cp, &g);
    if (g == 0) return NULL;
    drop_bitmap(f, e);

    int advance = 0, bearing = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    const float s = scale_of(info, px);
    f->arena.used = 0u;
    stbtt_GetGlyphHMetrics(info, g, &advance, &bearing);
    stbtt_GetGlyphBitmapBox(info, g, s, s, &x0, &y0, &x1, &y1);
    const bool blank = x1 <= x0 || y1 <= y0;
    *e = (entry_t){
        .codepoint = cp, .px = px, .used_at = ++f->clock, .has_bitmap = blank,
        .glyph = {
            .width = blank ? 0u : (uint16_t)(x1 - x0), .height = blank ? 0u : (uint16_t)(y1 - y0),
            .left = (int16_t)x0, .top = (int16_t)-y0,
            .advance = (int16_t)floorf((float)advance * s + 0.5f)
        }
    };
    return e;
}

static bool make_room(cart_font_t *f, uint32_t bytes)
{
    if (bytes > f->cache_limit) return false;
    while (f->cache_limit - f->cache_used < bytes) {
        entry_t *oldest = NULL;
        for (uint32_t i = 0u; i < SETS * WAYS; ++i) {
            entry_t *e = &f->cache[i / WAYS][i % WAYS];
            if (e->bitmap && (!oldest || e->used_at < oldest->used_at)) oldest = e;
        }
        if (!oldest) return false;
        drop_bitmap(f, oldest);
    }
    return true;
}

static void render(cart_font_t *f, const entry_t *e, uint8_t *dst)
{
    int g;
    const stbtt_fontinfo *info = find(f, e->codepoint, &g);
    const float s = scale_of(info, e->px);
    f->arena.used = 0u;
    memset(dst, 0, (size_t)e->glyph.width * e->glyph.height);
    stbtt_MakeGlyphBitmap(info, dst, e->glyph.width, e->glyph.height, e->glyph.width, s, s, g);
}

bool cart_font_glyph(cart_font_t *f, uint16_t px, uint32_t cp, cart_glyph_t *out, uint8_t *dst, size_t cap)
{
    if (px == 0u || cp > 0x10FFFFu) return false;
    bool ok = false;
    f->sys.lock_fn(f->sys.ctx);
    entry_t *e = look_up(f, px, cp);
    if (e) {
        const uint32_t bytes = (uint32_t)e->glyph.width * e->glyph.height;
        *out = e->glyph;
        ok = !dst || cap >= bytes;
        if (ok && dst && bytes != 0u) {
            if (!e->has_bitmap && make_room(f, bytes)) {
                e->bitmap = (uint8_t *)f->sys.alloc_fn(f->sys.ctx, bytes);
                if (e->bitmap) {
                    f->cache_used += bytes;
                    e->has_bitmap = true;
                    render(f, e, e->bitmap);
                }
            }
            if (e->bitmap) memcpy(dst, e->bitmap, bytes);
            else render(f, e, dst); /* too large to keep, or no memory */
        }
    }
    f->sys.unlock_fn(f->sys.ctx);
    return ok;
}

bool cart_font_advance(const cart_font_t *f, uint16_t px, uint32_t cp, int16_t *out)
{
    /* Reads the files and nothing else, so no lock. */
    int g;
    if (px == 0u || cp > 0x10FFFFu) return false;
    const stbtt_fontinfo *info = find(f, cp, &g);
    if (g == 0) return false;
    int advance = 0, bearing = 0;
    stbtt_GetGlyphHMetrics(info, g, &advance, &bearing);
    *out = (int16_t)floorf((float)advance * scale_of(info, px) + 0.5f);
    return true;
}
