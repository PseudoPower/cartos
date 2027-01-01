#include "window.h"

#include <SDL_keycode.h>

cart_sdl_t *window_open(desk_cfg_t *cfg)
{
    cart_sdl_t *w = cart_sdl_open("CartOS", cfg->width, cfg->height);
    if (!w) return NULL;
    cfg->pcm = cart_sdl_pcm(w);
    cfg->listen = cart_sdl_listen(w);
    cfg->wake = cart_sdl_wake;
    cfg->ctx = w;
    return w;
}

static uint32_t key_of(int32_t key)
{
    if (key >= SDLK_3 && key <= SDLK_7) return DESK_KEY_SOFT + (uint32_t)(key - SDLK_3);
    switch (key) {
    case SDLK_ESCAPE:
    case SDLK_BACKSPACE: return CART_KEY_BACK;
    case SDLK_m:
    case SDLK_TAB:       return CART_KEY_MENU;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
    case SDLK_SPACE:     return CART_KEY_SELECT;
    case SDLK_PAGEUP:    return CART_KEY_PREV;
    case SDLK_PAGEDOWN:  return CART_KEY_NEXT;
    case SDLK_LEFT:
    case SDLK_a:         return CART_KEY_LEFT;
    case SDLK_RIGHT:
    case SDLK_d:         return CART_KEY_RIGHT;
    case SDLK_UP:
    case SDLK_w:         return CART_KEY_UP;
    case SDLK_DOWN:
    case SDLK_s:         return CART_KEY_DOWN;
    case SDLK_h:
    case SDLK_HOME:      return DESK_KEY_HOME;
    case SDLK_MINUS:     return DESK_KEY_VOLUME_DOWN;
    case SDLK_EQUALS:    return DESK_KEY_VOLUME_UP;
    default:             return 0u;
    }
}

void window_run(cart_sdl_t *w, desk_t *d)
{
    for (;;) {
        uint32_t wait = desk_step(d);
        cart_sdl_present(w, &d->panel);
        /* Without a desktop the notice stays until the window is closed. */
        if (d->stop != CART_STOP_NONE && d->stop != CART_STOP_FALLBACK_FAILED) return;
        for (;;) { /* everything that is there, but wait only once */
            const cart_sdl_event_t e = cart_sdl_next(w, wait);
            wait = 0u;
            if (e.kind == CART_SDL_CLOSE) return;
            if (e.kind == CART_SDL_POINTER) cart_ui_lvgl_pointer(d->ui, e.x, e.y, e.pressed);
            if (e.kind == CART_SDL_KEY && key_of(e.key) != 0u) desk_key(d, key_of(e.key));
            if (e.kind == CART_SDL_NONE) break;
        }
    }
}
