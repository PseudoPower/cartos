/* The window, threads and sound output of cartos-host, on SDL's dummy drivers:
 * nothing appears and nothing is heard. */
#include "ref_apps.h"
#include "window.h"

#include <SDL.h>

#include <stdio.h>
#include <stdlib.h>

#undef NDEBUG
#include <assert.h>

static cart_sdl_t *w;
static desk_t     *d;

static void report(void)
{
    cart_audio_state_t s;
    (void)desk_audio(d, &s);
    (void)fprintf(stderr, "stuck: app %s, player %u error %d at %u ms, stop %d\n", desk_foreground(d), s.status,
                  (int)s.error, s.position_ms, (int)d->stop);
    abort();
}

/* Runs until cond holds; a real clock, so there is a limit. */
#define UNTIL(cond)                                                             \
    for (uint32_t i_ = 0u; !(cond); ++i_) {                                     \
        if (i_ == 2000u) report();                                                   \
        const uint32_t wait_ = desk_step(d);                                    \
        cart_sdl_present(w, &d->panel);                                         \
        (void)cart_sdl_next(w, wait_ < 5u ? wait_ : 5u);                        \
    }

static bool sees(const char *text) { return cart_ui_lvgl_find(d->ui, text, NULL, NULL); }

static void tap(const char *text)
{
    int32_t x = 0, y = 0;
    assert(cart_ui_lvgl_find(d->ui, text, &x, &y));
    cart_ui_lvgl_pointer(d->ui, x, y, true);
    cart_ui_lvgl_pointer(d->ui, x, y, false);
}

static void push_key(SDL_Keycode key)
{
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_KEYDOWN;
    e.key.keysym.sym = key;
    assert(SDL_PushEvent(&e) == 1);
}

static void push_quit(void)
{
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_QUIT;
    assert(SDL_PushEvent(&e) == 1);
}

/* What the window shows, at its own size. */
static uint32_t dark_pixels(void)
{
    SDL_Window *window = NULL;
    for (Uint32 id = 1u; !window && id < 32u; ++id) window = SDL_GetWindowFromID(id);
    SDL_Renderer *r = window ? SDL_GetRenderer(window) : NULL;
    SDL_Rect size = {0};
    assert(r && SDL_GetRendererOutputSize(r, &size.w, &size.h) == 0 && size.w > 0 && size.h > 0);
    uint32_t *pixels = (uint32_t *)malloc((size_t)size.w * (size_t)size.h * 4u);
    assert(pixels && SDL_RenderReadPixels(r, NULL, SDL_PIXELFORMAT_ARGB8888, pixels, size.w * 4) == 0);
    uint32_t dark = 0u;
    for (size_t i = 0u; i < (size_t)size.w * (size_t)size.h; ++i) dark += (pixels[i] & 0xFFu) < 64u ? 1u : 0u;
    free(pixels);
    return dark;
}

static cart_audio_state_t player(void)
{
    cart_audio_state_t s;
    assert(desk_audio(d, &s));
    return s;
}

int main(void)
{
    assert(setenv("SDL_VIDEODRIVER", "dummy", 1) == 0 && setenv("SDL_AUDIODRIVER", "dummy", 1) == 0);
    assert(setenv("SDL_RENDER_DRIVER", "software", 1) == 0); /* keeps the picture for reading */
    desk_cfg_t cfg = {
#ifdef CARTS_DIR
        .carts_dir = CARTS_DIR,
#endif
        .apps = &cart_ref_apps, .home = "launcher", .library = LIBRARY_DIR, .untouched = true, .width = 480u, .height = 800u,
        .dpi = 220u, .fmt = CART_PIX_I4, .threads = true
    };
    w = window_open(&cfg);
    assert(w);
    d = desk_create(&cfg);
    assert(d && desk_start(d, "launcher", NULL) == CART_OK);

    UNTIL(sees("音乐"));
    cart_sdl_present(w, &d->panel);
    const uint32_t dark = dark_pixels(); /* some text on white */
    assert(dark > 100u && dark < 480u * 800u / 4u);
    tap("音乐");
    UNTIL(sees("未播放"));
    tap("播放");
    UNTIL(player().status == CART_AUDIO_PLAYING && player().position_ms > 200u);

    /* A book with real workers, while the music goes on. */
    desk_key(d, DESK_KEY_HOME);
    UNTIL(sees("阅读"));
    tap("阅读");
    UNTIL(strcmp(desk_foreground(d), "inkbook_reader") == 0);
    UNTIL(sees("book"));
    tap("book");
    for (uint32_t i = 0u; !sees("字号"); ++i) { /* ignored until the book is open */
        if (i == 2000u) report();
        desk_key(d, CART_KEY_MENU);
        (void)desk_step(d);
        cart_sdl_present(w, &d->panel);
        while (cart_sdl_next(w, 0u).kind != CART_SDL_NONE) {}
        SDL_Delay(5u);
    }
    tap("目录");
    UNTIL(sees("第一章"));
    const uint32_t at = player().position_ms;
    UNTIL(player().position_ms > at + 200u);

    /* The real loop: keys arrive, closing ends it. */
    push_key(SDLK_ESCAPE);
    push_key(SDLK_h);
    push_quit();
    window_run(w, d);
    UNTIL(sees("阅读"));
#ifdef CARTS_DIR
    UNTIL(sees("星砂"));
    tap("星砂");
    UNTIL(sees("分数"));
    push_key(SDLK_s);
    push_key(SDLK_SPACE);
    push_key(SDLK_m);
    push_quit();
    window_run(w, d);
    UNTIL(sees("已暂停"));
    assert(player().status == CART_AUDIO_PLAYING);
    desk_key(d, CART_KEY_BACK);
    UNTIL(sees("阅读"));
#endif
    assert(d->stop == CART_STOP_NONE && desk_destroy(d)); /* playing until the end */
    cart_sdl_close(w);
    return 0;
}
