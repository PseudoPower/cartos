#ifndef CARTOS_WINDOW_H
#define CARTOS_WINDOW_H

/* Puts a desk into a window. */
#include "cart_sdl.h"
#include "desk.h"

/* Fills in sound and wake-up. */
cart_sdl_t *window_open(desk_cfg_t *cfg);
/* Until the window is closed or the host stops for good. */
void window_run(cart_sdl_t *w, desk_t *d);

#endif /* CARTOS_WINDOW_H */
