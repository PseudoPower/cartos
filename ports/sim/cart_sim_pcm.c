#include "cart_sim_pcm.h"

#include <string.h>

/* Brings the queue up to date with the clock. */
static void advance(cart_sim_pcm_t *s)
{
    const uint64_t now = s->now_us(s->clock);
    if (s->rate == 0u || s->paused || s->queue == 0u) {
        s->since = now;
        s->part = 0u;
        return;
    }
    const uint64_t total = (now - s->since) * s->rate / 1000000u;
    size_t n = (size_t)(total - s->part);
    if (n >= s->queue) {
        n = s->queue;
        s->dry = true;
        s->since = now;
        s->part = 0u;
    } else {
        s->part = total;
    }
    s->queue -= n;
    atomic_fetch_add(&s->frames, n);
}

static cart_err_t pcm_open(void *ctx, uint32_t rate, uint16_t channels)
{
    cart_sim_pcm_t *s = (cart_sim_pcm_t *)ctx;
    if (s->rate != 0u) return CART_ERR_BUSY;
    s->rate = rate;
    s->channels = channels;
    s->paused = s->dry = false;
    s->queue = 0u;
    atomic_fetch_add(&s->opens, 1u);
    return CART_OK;
}

static void pcm_close(void *ctx)
{
    cart_sim_pcm_t *s = (cart_sim_pcm_t *)ctx;
    advance(s);
    s->rate = 0u;
    s->queue = 0u;
    atomic_fetch_add(&s->closes, 1u);
}

static cart_err_t pcm_write(void *ctx, const int16_t *samples, size_t frames)
{
    cart_sim_pcm_t *s = (cart_sim_pcm_t *)ctx;
    advance(s);
    if (s->queue > s->rate) return CART_ERR_BUSY; /* holds a second and then some */
    if (s->dry) atomic_fetch_add(&s->gaps, 1u);
    s->dry = false;
    s->queue += frames;
    const size_t n = frames * s->channels;
    if (s->tape && n <= s->tape_cap - s->tape_len) {
        memcpy(s->tape + s->tape_len, samples, n * sizeof(*samples));
        s->tape_len += n;
    }
    return CART_OK;
}

static size_t pcm_queued(void *ctx)
{
    cart_sim_pcm_t *s = (cart_sim_pcm_t *)ctx;
    advance(s);
    return s->queue;
}

static void pcm_pause(void *ctx, bool on)
{
    cart_sim_pcm_t *s = (cart_sim_pcm_t *)ctx;
    advance(s);
    s->paused = on;
}

static void pcm_clear(void *ctx)
{
    cart_sim_pcm_t *s = (cart_sim_pcm_t *)ctx;
    advance(s);
    s->queue = 0u;
    s->dry = false;
}

void cart_sim_pcm_init(cart_sim_pcm_t *s, uint64_t (*now_us)(void *clock), void *clock)
{
    memset(s, 0, sizeof(*s));
    s->now_us = now_us;
    s->clock = clock;
    atomic_init(&s->gaps, 0u);
    atomic_init(&s->opens, 0u);
    atomic_init(&s->closes, 0u);
    atomic_init(&s->frames, 0u);
}

static bool listen_read(void *ctx, int16_t *mono, size_t n, uint32_t *rate)
{
    cart_sim_pcm_t *s = (cart_sim_pcm_t *)ctx;
    advance(s);
    if (s->rate == 0u || s->paused || s->queue == 0u) return false;
    *rate = s->rate;
    const uint64_t ms = s->now_us(s->clock) / 1000u;
    const uint32_t hz = 200u + (uint32_t)(ms % 4000u);
    uint32_t phase = 0u;
    for (size_t i = 0u; i < n; ++i) { /* a triangle */
        phase = (phase + hz * 65536u / s->rate) & 65535u;
        const int32_t v = (int32_t)(phase < 32768u ? phase : 65535u - phase) - 16384;
        mono[i] = (int16_t)(v / 2);
    }
    return true;
}

cart_listen_t cart_sim_pcm_listen(cart_sim_pcm_t *s) { return (cart_listen_t){.ctx = s, .read = listen_read}; }

cart_pcm_api_t cart_sim_pcm_interface(cart_sim_pcm_t *s)
{
    return (cart_pcm_api_t){
        .ctx = s, .open = pcm_open, .close = pcm_close, .write = pcm_write, .queued = pcm_queued,
        .pause = pcm_pause, .clear = pcm_clear
    };
}
