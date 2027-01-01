#include "ui_lvgl_priv.h"

/* A surface carries no palette and may have any stride, which LVGL's own decoder
 * cannot take. This one turns a few rows at a time into grey while drawing, so a
 * page is neither copied nor converted as a whole. */

static uint8_t luma(uint32_t r, uint32_t g, uint32_t b)
{
    return (uint8_t)((r * 77u + g * 150u + b * 29u + 128u) >> 8);
}

static void row_to_grey(const cart_surface_desc_t *s, uint32_t y, uint32_t x0, uint32_t n, uint8_t *out)
{
    const uint8_t *row = s->pixels + (size_t)y * s->stride;
    for (uint32_t i = 0u; i < n; ++i) {
        const uint32_t x = x0 + i;
        switch (s->fmt) {
        case CART_PIX_I1: out[i] = ((uint32_t)row[x / 8u] >> (7u - x % 8u)) & 1u ? 255u : 0u; break;
        case CART_PIX_I4: out[i] = (uint8_t)((((uint32_t)row[x / 2u] >> (x % 2u ? 0u : 4u)) & 15u) * 17u); break;
        case CART_PIX_L8: out[i] = row[x]; break;
        case CART_PIX_RGB565: {
            const uint32_t v = (uint32_t)row[x * 2u] | ((uint32_t)row[x * 2u + 1u] << 8);
            out[i] = luma((v >> 11) * 255u / 31u, ((v >> 5) & 63u) * 255u / 63u, (v & 31u) * 255u / 31u);
            break;
        }
        case CART_PIX_RGBA8888: {
            const uint8_t *p = &row[x * 4u];
            const uint32_t a = p[3];
            out[i] = (uint8_t)((luma(p[0], p[1], p[2]) * a + 255u * (255u - a) + 127u) / 255u);
            break;
        }
        }
    }
}

static uint32_t icon_pixel(const cart_icon_t *icon, uint32_t x, uint32_t y)
{
    const uint32_t two = icon->pixels[(y * icon->side + x) / 2u];
    return x % 2u ? two & 15u : two >> 4;
}

/* One for one, one from four, or four from one. */
static void icon_row(const uil_image_t *img, uint32_t y, uint32_t x0, uint32_t n, uint8_t *out)
{
    const cart_icon_t *icon = &img->icon;
    const uint32_t side = img->lv.header.w;
    for (uint32_t i = 0u; i < n; ++i) {
        const uint32_t x = x0 + i;
        uint32_t grey;
        if (icon->side > side) {
            grey = (icon_pixel(icon, 2u * x, 2u * y) + icon_pixel(icon, 2u * x + 1u, 2u * y) +
                    icon_pixel(icon, 2u * x, 2u * y + 1u) + icon_pixel(icon, 2u * x + 1u, 2u * y + 1u)) * 17u / 4u;
        } else {
            const uint32_t by = side / icon->side;
            grey = icon_pixel(icon, x / by, y / by) * 17u;
        }
        out[i] = (uint8_t)(img->reversed ? 255u - grey : grey);
    }
}

static const uil_image_t *ours(const lv_image_decoder_dsc_t *dsc)
{
    if (dsc->src_type != LV_IMAGE_SRC_VARIABLE) return NULL;
    const uil_image_t *img = (const uil_image_t *)dsc->src;
    return (img->lv.header.flags & LV_IMAGE_FLAGS_USER1) != 0u && (img->surface || img->icon.pixels) ? img : NULL;
}

static lv_result_t info(lv_image_decoder_t *d, lv_image_decoder_dsc_t *dsc, lv_image_header_t *out)
{
    (void)d;
    const uil_image_t *img = ours(dsc);
    if (!img) return LV_RESULT_INVALID;
    *out = img->lv.header;
    return LV_RESULT_OK;
}

static lv_result_t open_image(lv_image_decoder_t *d, lv_image_decoder_dsc_t *dsc)
{
    dsc->user_data = d->user_data; /* rows come from area() */
    return LV_RESULT_OK;
}

static lv_result_t area(lv_image_decoder_t *d, lv_image_decoder_dsc_t *dsc, const lv_area_t *full,
                        lv_area_t *done)
{
    (void)d;
    uil_surfaces_t *s = (uil_surfaces_t *)dsc->user_data;
    const uil_image_t *img = ours(dsc);
    const int32_t from = done->y1 == LV_COORD_MIN ? full->y1 : done->y2 + 1;
    const int32_t w = lv_area_get_width(full);
    if (!img || from > full->y2 || (size_t)w > s->rows_bytes / UIL_CHUNK_ROWS) return LV_RESULT_INVALID;
    const int32_t left = full->y2 - from + 1;
    const int32_t h = left < UIL_CHUNK_ROWS ? left : UIL_CHUNK_ROWS;
    for (int32_t i = 0; i < h; ++i) {
        if (img->surface) row_to_grey(img->surface, (uint32_t)(from + i), (uint32_t)full->x1, (uint32_t)w, s->rows + i * w);
        else icon_row(img, (uint32_t)(from + i), (uint32_t)full->x1, (uint32_t)w, s->rows + i * w);
    }
    *done = (lv_area_t){.x1 = full->x1, .y1 = from, .x2 = full->x2, .y2 = from + h - 1};
    if (lv_draw_buf_init(&s->chunk, (uint32_t)w, (uint32_t)h, LV_COLOR_FORMAT_L8, (uint32_t)w, s->rows,
                         (uint32_t)s->rows_bytes) != LV_RESULT_OK) {
        return LV_RESULT_INVALID;
    }
    dsc->decoded = &s->chunk;
    return LV_RESULT_OK;
}

bool uil_surfaces_init(uil_surfaces_t *s, uint8_t *rows, size_t bytes)
{
    s->rows = rows;
    s->rows_bytes = bytes;
    s->decoder = lv_image_decoder_create();
    if (!s->decoder) return false;
    s->decoder->user_data = s;
    lv_image_decoder_set_info_cb(s->decoder, info);
    lv_image_decoder_set_open_cb(s->decoder, open_image);
    lv_image_decoder_set_get_area_cb(s->decoder, area);
    return true;
}

void uil_image_set(uil_image_t *img, const cart_surface_desc_t *surface)
{
    *img = (uil_image_t){.surface = surface};
    if (!surface) return;
    img->lv.header = (lv_image_header_t){
        .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_L8, .flags = LV_IMAGE_FLAGS_USER1,
        .w = surface->width, .h = surface->height, .stride = surface->width
    };
    img->lv.data = (const uint8_t *)img; /* never read: rows come from area() */
}

void uil_image_set_icon(uil_image_t *img, const cart_icon_t *icon, uint32_t side)
{
    const cart_surface_desc_t like = {.width = (uint16_t)side, .height = (uint16_t)side};
    uil_image_set(img, icon ? &like : NULL);
    img->surface = NULL;
    if (icon) img->icon = *icon;
}

void uil_image_draw(const uil_image_t *img, lv_layer_t *layer, const lv_area_t *at)
{
    if (!img->surface && !img->icon.pixels) return;
    lv_draw_image_dsc_t d;
    lv_draw_image_dsc_init(&d);
    d.src = img;
    const lv_area_t box = {.x1 = at->x1, .y1 = at->y1, .x2 = at->x1 + img->lv.header.w - 1,
                           .y2 = at->y1 + img->lv.header.h - 1};
    lv_draw_image(layer, &d, &box);
}
