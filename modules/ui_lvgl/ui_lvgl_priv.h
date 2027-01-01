#ifndef CARTOS_UI_LVGL_PRIV_H
#define CARTOS_UI_LVGL_PRIV_H

#include "cart_ui_lvgl.h"
#include "uil_mem.h"

#include "lvgl_private.h" /* lv_image_decoder_t */

/* ---- uil_surface.c: an image source that reads raw rows while drawing ---- */
typedef struct {
    lv_image_dsc_t             lv; /* first. LVGL takes it for one of its own images and insists on data */
    const cart_surface_desc_t *surface;
    cart_icon_t                icon;     /* instead of a surface, shown at lv.header.w */
    bool                       reversed; /* icon: white on black */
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
/* side: CART_ICON_SIDE or half of it, whatever the icon has. */
void uil_image_set_icon(uil_image_t *img, const cart_icon_t *icon, uint32_t side);
void uil_image_draw(const uil_image_t *img, lv_layer_t *layer, const lv_area_t *at);

/* ---- uil_font.c: lv_font_t over the shared font ---- */
typedef struct {
    lv_font_t    lv;
    cart_font_t *font;
    uint16_t     px;
} uil_font_t;

void uil_font_init(uil_font_t *f, cart_font_t *font, uint16_t px, const lv_font_t *fallback);

/* ---- uil_visual.c: the picture of CART_UI_VISUAL ---- */
typedef struct uil_visual uil_visual_t;

uil_visual_t *uil_visual_create(const cart_sys_hal_t *sys, const cart_listen_t *listen, uint32_t width);
void uil_visual_destroy(uil_visual_t *v);
/* False if nothing moves any more; then it drew nothing, unless the last picture
 * was stale. */
bool uil_visual_draw(uil_visual_t *v, const cart_panel_t *p, const lv_area_t *at, uint32_t style, uint32_t ms,
                     bool stale);

#endif /* CARTOS_UI_LVGL_PRIV_H */
