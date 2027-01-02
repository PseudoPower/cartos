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

/* ---- uil_input.c: lines to write in, with a keyboard ---- */
typedef struct uil_input uil_input_t;

typedef struct {
    const lv_font_t *font;  /* of the text and of letters on keys */
    const lv_font_t *small; /* of words on keys */
    int32_t          key_h, line, radius;
} uil_input_look_t;

/* Draws in obj, which the caller made and deletes before lv_free() of this. */
uil_input_t *uil_input_create(lv_obj_t *obj, const uil_input_look_t *look);
void         uil_input_set(uil_input_t *in, const uint8_t *text, size_t len); /* at most CART_UI_TEXT_MAX */
void         uil_input_plain(uil_input_t *in, bool on); /* see STYLE in cart_ui_v1.h */
const char  *uil_input_get(uil_input_t *in, size_t *out_len);
/* A key counts where the finger is lifted if that is where it came down. */
void uil_input_down(uil_input_t *in, int32_t x, int32_t y);
void uil_input_up(uil_input_t *in, int32_t x, int32_t y);
/* The finger has stayed. True if that did something and will again. */
bool uil_input_hold(uil_input_t *in);
/* For replay and tests: the middle of the key with this text. */
bool uil_input_find(const uil_input_t *in, const char *text, int32_t *out_x, int32_t *out_y);

#endif /* CARTOS_UI_LVGL_PRIV_H */
