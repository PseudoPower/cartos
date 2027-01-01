#ifndef CARTOS_UI_LVGL_PRIV_H
#define CARTOS_UI_LVGL_PRIV_H

#include "cart_ui_lvgl.h"
#include "uil_mem.h"

#include "lvgl_private.h" /* lv_image_decoder_t */

/* ---- uil_surface.c: an image source that reads raw rows while drawing ---- */
typedef struct {
    lv_image_header_t          header; /* first, LVGL looks at it */
    const cart_surface_desc_t *surface;
} uil_image_t;

#define UIL_CHUNK_ROWS 16

typedef struct {
    lv_image_decoder_t *decoder;
    lv_draw_buf_t       chunk; /* some rows in grey */
    uint8_t            *rows;
    size_t              rows_bytes;
} uil_surfaces_t;

bool uil_surfaces_init(uil_surfaces_t *s, uint8_t *rows, size_t bytes);
void uil_image_set(uil_image_t *img, const cart_surface_desc_t *surface);
void uil_image_draw(const uil_image_t *img, lv_layer_t *layer, const lv_area_t *at);

/* ---- uil_font.c: lv_font_t over the shared font ---- */
typedef struct {
    lv_font_t    lv;
    cart_font_t *font;
    uint16_t     px;
} uil_font_t;

void uil_font_init(uil_font_t *f, cart_font_t *font, uint16_t px, const lv_font_t *fallback);

#endif /* CARTOS_UI_LVGL_PRIV_H */
