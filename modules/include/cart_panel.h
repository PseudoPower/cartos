#ifndef CARTOS_PANEL_H
#define CARTOS_PANEL_H

/* What a UI backend draws on. The port owns the physical frame and its format. */
#include "cart_abi_types.h"

typedef struct {
    void    *ctx;
    uint16_t width;  /* logical pixels */
    uint16_t height;
    uint16_t dpi;
    uint32_t caps;   /* CART_UI_CAP_* */
    /* 8-bit grey rows for one rectangle, 0 black, borrowed during the call.
     * last marks the end of a frame; hint then says how to refresh. */
    void   (*flush)(void *ctx, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                    const uint8_t *grey, size_t stride, bool last, cart_refresh_hint_t hint);
    /* Optional, for moving pictures: pixels that are places in a palette of RGB565.
     * Without it they come through flush, in grey. */
    void   (*blit)(void *ctx, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                   const uint8_t *pixels, size_t stride, const uint16_t *palette, bool last);
} cart_panel_t;

#endif /* CARTOS_PANEL_H */
