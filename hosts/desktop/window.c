#include "window.h"

#include "paper_keys.h"

#include <SDL_keycode.h>

/* A keyboard has no long presses; holding a key is the business of the computer, which
 * then says again that it went down. */
#define KEY(k)     ((uint16_t)((uint32_t)(k) | (uint32_t)(k) >> 16)) /* arrows and the like have high bits */
#define MEANS(k, a) {KEY(k), NULL, CART_KEYS_KEYBOARD, 0u, {(a), CART_ACTION_NONE}}

static const mod_keys_key_t keys[] = {
    MEANS(SDLK_3, CART_ACTION_SOFT), MEANS(SDLK_4, CART_ACTION_SOFT + 1), MEANS(SDLK_5, CART_ACTION_SOFT + 2),
    MEANS(SDLK_6, CART_ACTION_SOFT + 3), MEANS(SDLK_7, CART_ACTION_SOFT + 4),
    MEANS(SDLK_ESCAPE, CART_KEY_BACK), MEANS(SDLK_BACKSPACE, CART_KEY_BACK),
    MEANS(SDLK_m, CART_KEY_MENU), MEANS(SDLK_TAB, CART_KEY_MENU),
    MEANS(SDLK_RETURN, CART_KEY_SELECT), MEANS(SDLK_KP_ENTER, CART_KEY_SELECT), MEANS(SDLK_SPACE, CART_KEY_SELECT),
    MEANS(SDLK_PAGEUP, CART_KEY_PREV), MEANS(SDLK_PAGEDOWN, CART_KEY_NEXT),
    MEANS(SDLK_LEFT, CART_KEY_LEFT), MEANS(SDLK_a, CART_KEY_LEFT),
    MEANS(SDLK_RIGHT, CART_KEY_RIGHT), MEANS(SDLK_d, CART_KEY_RIGHT),
    MEANS(SDLK_UP, CART_KEY_UP), MEANS(SDLK_w, CART_KEY_UP), MEANS(SDLK_DOWN, CART_KEY_DOWN), MEANS(SDLK_s, CART_KEY_DOWN),
    MEANS(SDLK_h, CART_ACTION_HOME), MEANS(SDLK_HOME, CART_ACTION_HOME),
    MEANS(SDLK_MINUS, CART_ACTION_VOLUME_DOWN), MEANS(SDLK_EQUALS, CART_ACTION_VOLUME_UP)
};
static const mod_keys_device_t keyboard = {.key = keys, .count = sizeof(keys) / sizeof(keys[0])};

cart_sdl_t *window_open(desk_cfg_t *cfg)
{
    cart_sdl_t *w = cart_sdl_open("CartOS", cfg->width, cfg->height);
    if (!w) return NULL;
    cfg->pcm = cart_sdl_pcm(w);
    cfg->listen = cart_sdl_listen(w);
    cfg->wake = cart_sdl_wake;
    cfg->ctx = w;
    if (!cfg->keys) cfg->keys = &keyboard;
    return w;
}

/* One finger on a keyboard for each key a 4.7 has. */
static uint16_t on_paper(int32_t key)
{
    switch (key) {
    case SDLK_LEFT:   return PAPER_KEY_COVER_PREV;
    case SDLK_DOWN:   return PAPER_KEY_COVER_HOME;
    case SDLK_RIGHT:  return PAPER_KEY_COVER_NEXT;
    case SDLK_EQUALS: return PAPER_KEY_VOLUME_UP;
    case SDLK_MINUS:  return PAPER_KEY_VOLUME_DOWN;
    case SDLK_h:      return PAPER_KEY_BOOT;
    default:          return UINT16_MAX;
    }
}

static void press(const desk_t *d, const cart_sdl_event_t *e)
{
    const bool own = d->cfg.keys == &keyboard;
    const uint16_t key = own ? KEY(e->key) : on_paper(e->key);
    if (!e->pressed) mod_keys_up(d->keys, key, 0u);
    else if (own || !e->again) mod_keys_down(d->keys, key, 0u);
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
            if (e.kind == CART_SDL_KEY) press(d, &e);
            if (e.kind == CART_SDL_NONE) break;
        }
    }
}
