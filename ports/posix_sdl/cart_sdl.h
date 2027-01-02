#ifndef CARTOS_SDL_H
#define CARTOS_SDL_H

/* A window that shows a panel in memory, mouse and keys, and sound output.
 * Main thread, except for cart_sdl_wake() and the sound, which belongs to
 * whoever plays. */
#include "cart_pcm.h"
#include "cart_listen.h"
#include "cart_soft_panel.h"

typedef struct cart_sdl cart_sdl_t;

typedef enum {
    CART_SDL_NONE = 0,  /* time is up, or somebody called cart_sdl_wake() */
    CART_SDL_CLOSE = 1,
    CART_SDL_POINTER = 2,
    CART_SDL_KEY = 3
} cart_sdl_kind_t;

typedef struct {
    cart_sdl_kind_t kind;
    int32_t         x, y; /* POINTER, in pixels of the panel */
    bool            pressed; /* KEY too */
    bool            again;   /* KEY: has been down for a while */
    int32_t         key;     /* KEY: an SDL_Keycode */
} cart_sdl_event_t;

/* NULL after an explanation on stderr. Without a sound device only playing fails. */
cart_sdl_t    *cart_sdl_open(const char *title, uint16_t width, uint16_t height);
void           cart_sdl_close(cart_sdl_t *s);
/* Shows what changed in the panel since the last time, or all of it after the
 * window was covered. */
void           cart_sdl_present(cart_sdl_t *s, cart_soft_panel_t *panel);
/* Waits up to ms for the next event; 0 only looks. */
cart_sdl_event_t cart_sdl_next(cart_sdl_t *s, uint32_t ms);
void           cart_sdl_wake(void *s); /* any thread */
cart_pcm_api_t cart_sdl_pcm(cart_sdl_t *s);
cart_listen_t   cart_sdl_listen(cart_sdl_t *s); /* of what cart_sdl_pcm() plays */

#endif /* CARTOS_SDL_H */
