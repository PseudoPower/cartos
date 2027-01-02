#ifndef CARTOS_SOFT_PANEL_H
#define CARTOS_SOFT_PANEL_H

/* A panel in memory, holding pixels in the format a real one would take. */
#include "cart_panel.h"

typedef struct {
    uint16_t            width, height;
    uint32_t            stride;
    cart_pixel_fmt_t    fmt;     /* CART_PIX_I1, CART_PIX_I4 or CART_PIX_L8 */
    uint8_t            *pixels;
    uint32_t            frames;  /* without those that changed nothing and did not ask for a clean picture */
    bool                touched; /* by the frame being drawn */
    cart_refresh_hint_t hint;    /* of the last frame */
    uint32_t            x0, y0, x1, y1; /* changed since the last take, empty if x0 == x1 */
} cart_soft_panel_t;

cart_err_t   cart_soft_panel_init(cart_soft_panel_t *p, uint16_t width, uint16_t height, cart_pixel_fmt_t fmt);
/* On pixels of somebody else, as they are: no deinit then. */
cart_err_t   cart_soft_panel_wrap(cart_soft_panel_t *p, uint16_t width, uint16_t height, cart_pixel_fmt_t fmt,
                                  uint8_t *pixels, uint32_t stride);
void         cart_soft_panel_deinit(cart_soft_panel_t *p);
cart_panel_t cart_soft_panel_interface(cart_soft_panel_t *p, uint16_t dpi, uint32_t caps);

/* 0 black .. 255 white */
uint8_t cart_soft_panel_grey(const cart_soft_panel_t *p, uint32_t x, uint32_t y);
cart_err_t cart_soft_panel_save_png(const cart_soft_panel_t *p, const char *path);

#endif /* CARTOS_SOFT_PANEL_H */
