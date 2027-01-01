#ifndef CARTOS_ICON_H
#define CARTOS_ICON_H

/* Icons of applications: square, 16 greys as in CART_PIX_I4, black on white. */
#include <stdbool.h>
#include <stdint.h>

#define CART_ICON_SIDE  96u /* as made; devices may keep them at half of it */
#define CART_ICON_BYTES (CART_ICON_SIDE * CART_ICON_SIDE / 2u)

typedef struct {
    const uint8_t *pixels; /* side * side / 2 bytes, first pixel in the high half */
    uint16_t       side;   /* CART_ICON_SIDE or half of it */
} cart_icon_t;

typedef struct {
    void *ctx;
    /* False if there is none. The pixels stay as long as the application is known. */
    bool (*find)(void *ctx, const char *app_id, cart_icon_t *out);
} cart_icons_t;

#endif /* CARTOS_ICON_H */
