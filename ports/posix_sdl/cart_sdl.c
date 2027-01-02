#include "cart_sdl.h"

#include <SDL.h>

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

#define SEEN 16384u /* frames kept for listening, a power of two */

struct cart_sdl {
    SDL_Window   *window;
    SDL_Renderer *renderer;
    SDL_Texture  *texture;
    uint32_t     *line;     /* one row in the format of the texture */
    uint16_t      width, height;
    bool          exposed;
    Uint32        wake_event;
    atomic_bool   waking;   /* one wake event in the queue is enough */

    SDL_AudioDeviceID device; /* 0 = closed */
    uint32_t      rate;
    uint32_t      frame_bytes;
    uint32_t      latency;  /* frames inside the device, beyond its queue */
    bool          sounding; /* something was written since open or clear */
    bool          drained;  /* the queue is empty, since empty_at */
    Uint64        empty_at;

    SDL_mutex    *seen_lock;   /* what was written lately, one channel */
    int16_t       seen[SEEN];
    uint32_t      seen_at;     /* frames written since open or clear */
    uint32_t      seen_rate;   /* 0 = nothing sounds */
};

static cart_sdl_t *give_up(cart_sdl_t *s, const char *what)
{
    (void)fprintf(stderr, "cartos-host: %s: %s\n", what, SDL_GetError());
    cart_sdl_close(s);
    return NULL;
}

cart_sdl_t *cart_sdl_open(const char *title, uint16_t width, uint16_t height)
{
    cart_sdl_t *s = (cart_sdl_t *)calloc(1u, sizeof(*s));
    if (!s) return NULL;
    s->width = width;
    s->height = height;
    s->exposed = true;
    atomic_init(&s->waking, false);
    (void)SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return give_up(s, "no display");
    s->seen_lock = SDL_CreateMutex();
    if (!s->seen_lock) return give_up(s, "no memory");
    (void)SDL_InitSubSystem(SDL_INIT_AUDIO); /* else opening a device will fail */
    s->wake_event = SDL_RegisterEvents(1);
    s->line = (uint32_t *)malloc((size_t)width * sizeof(*s->line));
    if (!s->line) return give_up(s, "no memory");

    /* Half size shows every pixel on a high density screen. */
    SDL_Rect room = {0, 0, 1280, 800};
    (void)SDL_GetDisplayUsableBounds(0, &room);
    float scale = 1.0f;
    const float fit = (float)(room.h - 40) / (float)height; /* room for the title */
    if (fit < scale) scale = fit;
    if ((float)room.w / (float)width < scale) scale = (float)room.w / (float)width;
    /* A tiny panel in whole steps, so that its pixels stay square. */
    for (int k = 2; k * width <= room.w / 2 && k * height <= room.h / 2; ++k) scale = (float)k;
    s->window = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                 (int)((float)width * scale), (int)((float)height * scale),
                                 SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!s->window) return give_up(s, "no window");
    s->renderer = SDL_CreateRenderer(s->window, -1, 0);
    if (!s->renderer) return give_up(s, "no renderer");
    (void)SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, scale > 1.0f ? "nearest" : "linear");
    /* Also turns mouse positions into panel pixels. */
    if (SDL_RenderSetLogicalSize(s->renderer, width, height) != 0) return give_up(s, "cannot scale");
    s->texture = SDL_CreateTexture(s->renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, width, height);
    return s->texture ? s : give_up(s, "no texture");
}

void cart_sdl_close(cart_sdl_t *s)
{
    if (!s) return;
    if (s->device != 0u) SDL_CloseAudioDevice(s->device);
    if (s->texture) SDL_DestroyTexture(s->texture);
    if (s->renderer) SDL_DestroyRenderer(s->renderer);
    if (s->window) SDL_DestroyWindow(s->window);
    if (s->seen_lock) SDL_DestroyMutex(s->seen_lock);
    free(s->line);
    free(s);
    SDL_Quit();
}

void cart_sdl_present(cart_sdl_t *s, cart_soft_panel_t *p)
{
    if (p->x0 == p->x1 && !s->exposed) return;
    for (uint32_t y = p->y0; p->x0 != p->x1 && y < p->y1; ++y) {
        for (uint32_t x = p->x0; x < p->x1; ++x) {
            s->line[x - p->x0] = 0xFF000000u | (uint32_t)cart_soft_panel_grey(p, x, y) * 0x010101u;
        }
        const SDL_Rect r = {(int)p->x0, (int)y, (int)(p->x1 - p->x0), 1};
        (void)SDL_UpdateTexture(s->texture, &r, s->line, (int)((size_t)r.w * sizeof(*s->line)));
    }
    p->x0 = p->x1 = 0u;
    s->exposed = false;
    (void)SDL_SetRenderDrawColor(s->renderer, 0x60, 0x60, 0x60, 0xFF);
    (void)SDL_RenderClear(s->renderer);
    (void)SDL_RenderCopy(s->renderer, s->texture, NULL, NULL);
    SDL_RenderPresent(s->renderer);
}

/* NONE for events that mean nothing to the host. */
static cart_sdl_event_t translate(cart_sdl_t *s, const SDL_Event *e)
{
    cart_sdl_event_t out = {.kind = CART_SDL_NONE};
    if (e->type == s->wake_event) {
        atomic_store(&s->waking, false);
        return out;
    }
    switch (e->type) {
    case SDL_QUIT:
        out.kind = CART_SDL_CLOSE;
        break;
    case SDL_MOUSEMOTION:
        if ((e->motion.state & SDL_BUTTON_LMASK) != 0u) {
            out = (cart_sdl_event_t){.kind = CART_SDL_POINTER, .x = e->motion.x, .y = e->motion.y, .pressed = true};
        }
        break;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        if (e->button.button == SDL_BUTTON_LEFT) {
            out = (cart_sdl_event_t){
                .kind = CART_SDL_POINTER, .x = e->button.x, .y = e->button.y,
                .pressed = e->type == SDL_MOUSEBUTTONDOWN
            };
        }
        break;
    case SDL_KEYDOWN:
    case SDL_KEYUP:
        out = (cart_sdl_event_t){
            .kind = CART_SDL_KEY, .pressed = e->type == SDL_KEYDOWN, .again = e->key.repeat != 0u, .key = e->key.keysym.sym
        };
        break;
    case SDL_WINDOWEVENT:
        s->exposed = true;
        break;
    default:
        break;
    }
    return out;
}

cart_sdl_event_t cart_sdl_next(cart_sdl_t *s, uint32_t ms)
{
    SDL_Event e;
    const int got = ms == 0u ? SDL_PollEvent(&e) : SDL_WaitEventTimeout(&e, ms > 60000u ? 60000 : (int)ms);
    if (got == 0) return (cart_sdl_event_t){.kind = CART_SDL_NONE};
    return translate(s, &e);
}

void cart_sdl_wake(void *ctx)
{
    cart_sdl_t *s = (cart_sdl_t *)ctx;
    if (atomic_exchange(&s->waking, true)) return;
    SDL_Event e;
    SDL_zero(e);
    e.type = s->wake_event;
    if (SDL_PushEvent(&e) != 1) atomic_store(&s->waking, false);
}

/* ---- Sound ---- */

static void see(cart_sdl_t *s, uint32_t rate)
{
    (void)SDL_LockMutex(s->seen_lock);
    s->seen_at = 0u;
    s->seen_rate = rate;
    (void)SDL_UnlockMutex(s->seen_lock);
}

static cart_err_t pcm_open(void *ctx, uint32_t rate, uint16_t channels)
{
    cart_sdl_t *s = (cart_sdl_t *)ctx;
    if (s->device != 0u) return CART_ERR_BUSY;
    const SDL_AudioSpec want = {
        .freq = (int)rate, .format = AUDIO_S16SYS, .channels = (Uint8)channels, .samples = 1024
    };
    SDL_AudioSpec got;
    const SDL_AudioDeviceID device = SDL_OpenAudioDevice(NULL, 0, &want, &got, 0); /* SDL converts */
    if (device == 0u) {
        (void)fprintf(stderr, "cartos-host: no sound: %s\n", SDL_GetError());
        return CART_ERR_IO;
    }
    (void)SDL_LockMutex(s->seen_lock);
    s->device = device;
    s->rate = rate;
    s->frame_bytes = 2u * channels;
    (void)SDL_UnlockMutex(s->seen_lock);
    s->latency = (uint32_t)got.samples * 2u;
    s->sounding = s->drained = false;
    see(s, rate);
    SDL_PauseAudioDevice(s->device, 0);
    return CART_OK;
}

static void pcm_close(void *ctx)
{
    cart_sdl_t *s = (cart_sdl_t *)ctx;
    see(s, 0u);
    (void)SDL_LockMutex(s->seen_lock);
    if (s->device != 0u) SDL_CloseAudioDevice(s->device);
    s->device = 0u;
    (void)SDL_UnlockMutex(s->seen_lock);
}

static cart_err_t pcm_write(void *ctx, const int16_t *samples, size_t frames)
{
    cart_sdl_t *s = (cart_sdl_t *)ctx;
    if (SDL_QueueAudio(s->device, samples, (Uint32)(frames * s->frame_bytes)) != 0) return CART_ERR_IO;
    s->sounding = true;
    s->drained = false;
    const uint32_t channels = s->frame_bytes / 2u;
    (void)SDL_LockMutex(s->seen_lock);
    for (size_t i = 0u; i < frames; ++i) {
        s->seen[s->seen_at++ % SEEN] = (int16_t)((samples[i * channels] + samples[i * channels + channels - 1u]) / 2);
    }
    (void)SDL_UnlockMutex(s->seen_lock);
    return CART_OK;
}

/* SDL forgets a sample when the device fetches it, a moment before it is heard.
 * Without that moment the end of a track would be cut off. */
static size_t pcm_queued(void *ctx)
{
    cart_sdl_t *s = (cart_sdl_t *)ctx;
    const size_t queue = SDL_GetQueuedAudioSize(s->device) / s->frame_bytes;
    if (!s->sounding) return 0u;
    if (queue != 0u) return queue + s->latency;
    const Uint64 now = SDL_GetTicks64();
    if (!s->drained) {
        s->drained = true;
        s->empty_at = now;
    }
    const Uint64 since = (now - s->empty_at) * s->rate / 1000u;
    return since < s->latency ? (size_t)(s->latency - since) : 0u;
}

static void pcm_pause(void *ctx, bool on)
{
    cart_sdl_t *s = (cart_sdl_t *)ctx;
    SDL_PauseAudioDevice(s->device, on ? 1 : 0);
    (void)SDL_LockMutex(s->seen_lock);
    s->seen_rate = on ? 0u : s->rate;
    (void)SDL_UnlockMutex(s->seen_lock);
}

static void pcm_clear(void *ctx)
{
    cart_sdl_t *s = (cart_sdl_t *)ctx;
    SDL_ClearQueuedAudio(s->device);
    s->sounding = s->drained = false;
    see(s, s->rate);
}

/* Any thread. What the device has fetched already is heard by now, more or less. */
static bool listen_read(void *ctx, int16_t *mono, size_t n, uint32_t *rate)
{
    cart_sdl_t *s = (cart_sdl_t *)ctx;
    (void)SDL_LockMutex(s->seen_lock);
    size_t queue = s->device != 0u && s->seen_rate != 0u ? SDL_GetQueuedAudioSize(s->device) / s->frame_bytes : 0u;
    if (queue > SEEN) queue = SEEN;
    if (queue > s->seen_at) queue = s->seen_at;
    for (size_t i = 0u; i < n && queue != 0u; ++i) {
        mono[i] = i < queue ? s->seen[(s->seen_at - (uint32_t)(queue - i)) % SEEN] : 0;
    }
    *rate = s->rate;
    (void)SDL_UnlockMutex(s->seen_lock);
    return queue != 0u;
}

cart_listen_t cart_sdl_listen(cart_sdl_t *s) { return (cart_listen_t){.ctx = s, .read = listen_read}; }

cart_pcm_api_t cart_sdl_pcm(cart_sdl_t *s)
{
    return (cart_pcm_api_t){
        .ctx = s, .open = pcm_open, .close = pcm_close, .write = pcm_write, .queued = pcm_queued,
        .pause = pcm_pause, .clear = pcm_clear
    };
}
