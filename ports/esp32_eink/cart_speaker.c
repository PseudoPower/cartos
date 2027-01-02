#include "cart_speaker.h"

#include <math.h>
#include <string.h>

#define PI     3.14159265f
#define ENOUGH 5u  /* a second divided by this is queued before sound begins */
#define WAITS  15u /* or so many buffers later, as what is short may be all */

static uint32_t later(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0 ? a : b; }

/* ---- Interrupt ---- */

static void fill(void *user, int16_t *out, size_t frames)
{
    cart_speaker_t *s = (cart_speaker_t *)user;
    const uint32_t taken = atomic_load(&s->taken);
    uint32_t at = later(taken, atomic_load(&s->floor));
    const uint32_t there = atomic_load(&s->halted) ? 0u : atomic_load(&s->written) - at;
    if (there == 0u || at != taken) {
        s->low = true;
        s->waited = 0u;
    }
    if (there >= s->cfg.audio->rate / ENOUGH || (there != 0u && s->waited++ == WAITS)) s->low = false;
    const uint32_t n = s->low ? 0u : there < frames ? there : (uint32_t)frames;
    const int32_t factor = (int32_t)atomic_load(&s->factor);
    for (uint32_t i = 0u; i < n; ++i) out[i] = (int16_t)(s->ring[(at + i) % CART_SPEAKER_RING] * factor / 256);
    memset(out + n, 0, (frames - n) * sizeof(*out));
    at += n;
    if (n != 0u && n == there) atomic_store(&s->dries, atomic_load(&s->dries) + 1u);
    atomic_store(&s->taken, at);
    atomic_store(&s->heard, s->past[s->oldest]); /* this buffer has just been played */
    s->past[s->oldest] = at;
    s->oldest = (s->oldest + 1u) % s->cfg.audio->buffers;
}

/* ---- On and off, under the lock ---- */

static cart_err_t turn_on(cart_speaker_t *s)
{
    if (s->on) return CART_OK;
    /* What was in the buffers when it was turned off has not been heard. */
    const uint32_t from = later(atomic_load(&s->heard), atomic_load(&s->floor));
    atomic_store(&s->taken, from);
    atomic_store(&s->heard, from);
    for (uint32_t i = 0u; i < CART_SPEAKER_BUFFERS; ++i) s->past[i] = from;
    s->oldest = s->waited = 0u;
    s->low = true;
    if (!cart_guard_enter(&s->cfg.running)) return CART_ERR_IO;
    s->on = s->cfg.audio->ops->start(s->cfg.audio->ctx, fill, s) == BSP_OK;
    if (!s->on) cart_guard_leave(&s->cfg.running);
    return s->on ? CART_OK : CART_ERR_IO;
}

uint32_t cart_speaker_rest(cart_speaker_t *s, bool now)
{
    uint32_t wait = UINT32_MAX;
    s->cfg.sys.lock_fn(s->cfg.sys.ctx);
    if (s->on && (now || !s->is_open || s->paused)) {
        const uint64_t ms = (s->cfg.sys.now_us(s->cfg.sys.ctx) - s->idle_since) / 1000u;
        if (now || ms >= s->cfg.linger_ms) {
            (void)s->cfg.audio->ops->stop(s->cfg.audio->ctx);
            s->on = false;
            cart_guard_leave(&s->cfg.running);
        } else {
            wait = s->cfg.linger_ms - (uint32_t)ms;
        }
    }
    s->cfg.sys.unlock_fn(s->cfg.sys.ctx);
    return wait;
}

/* ---- Another rate ---- */

/* A windowed sinc, x input frames from its middle. */
static float tap(float x, float cut)
{
    const float sinc = fabsf(x) < 1e-6f ? 2.0f * cut : sinf(2.0f * PI * cut * x) / (PI * x);
    return sinc * (0.54f + 0.46f * cosf(PI * x / ((float)CART_SPEAKER_TAPS / 2.0f)));
}

/* One for each of the places between two input frames. */
static void make_filter(cart_speaker_t *s, uint32_t rate)
{
    const float lower = (float)(rate < s->cfg.audio->rate ? rate : s->cfg.audio->rate);
    const float cut = 0.45f * lower / (float)rate; /* of the input rate */
    for (uint32_t p = 0u; p <= CART_SPEAKER_PHASES; ++p) {
        const float from = 1.0f - (float)CART_SPEAKER_TAPS / 2.0f - (float)p / (float)CART_SPEAKER_PHASES;
        float sum = 0.0f;
        for (uint32_t i = 0u; i < CART_SPEAKER_TAPS; ++i) sum += tap(from + (float)i, cut);
        for (uint32_t i = 0u; i < CART_SPEAKER_TAPS; ++i) {
            s->filter[p][i] = (int16_t)lrintf(tap(from + (float)i, cut) / sum * 16384.0f);
        }
    }
    s->rate = rate;
    s->step = ((uint64_t)rate << 32) / s->cfg.audio->rate;
}

static int32_t weigh(const int16_t *in, const int16_t *tap)
{
    int32_t sum = 0;
    for (uint32_t i = 0u; i < CART_SPEAKER_TAPS; ++i) sum += in[i] * tap[i];
    return sum;
}

static int16_t between(const cart_speaker_t *s, uint64_t at)
{
    const int16_t *in = s->mono + (at >> 32);
    const uint32_t fine = ((uint32_t)at >> 16) * CART_SPEAKER_PHASES; /* 16.16 */
    const int64_t a = weigh(in, s->filter[fine >> 16]), b = weigh(in, s->filter[(fine >> 16) + 1u]);
    const int64_t v = (a + (b - a) * (int64_t)(fine & 0xFFFFu) / 65536) / 16384;
    return (int16_t)(v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : v);
}

/* ---- cart_pcm_api_t, the audio thread ---- */

static void drop(cart_speaker_t *s)
{
    atomic_store(&s->floor, atomic_load(&s->written));
    s->dries_seen = atomic_load(&s->dries);
    s->at = 0u;
    s->have = CART_SPEAKER_TAPS / 2u; /* of silence, so that the first frame is in the middle of the filter */
    memset(s->mono, 0, s->have * sizeof(s->mono[0]));
}

static cart_err_t pcm_open(void *ctx, uint32_t rate, uint16_t channels)
{
    cart_speaker_t *s = (cart_speaker_t *)ctx;
    if (s->is_open) return CART_ERR_BUSY;
    if (rate < 8000u || rate > 48000u || channels < 1u || channels > 2u) return CART_ERR_VERSION;
    if (rate != s->rate) make_filter(s, rate);
    s->channels = channels;
    drop(s);
    atomic_store(&s->halted, false);
    s->cfg.sys.lock_fn(s->cfg.sys.ctx);
    const cart_err_t err = turn_on(s);
    s->is_open = err == CART_OK;
    s->paused = false;
    s->cfg.sys.unlock_fn(s->cfg.sys.ctx);
    return err;
}

static void pcm_close(void *ctx)
{
    cart_speaker_t *s = (cart_speaker_t *)ctx;
    drop(s);
    s->cfg.sys.lock_fn(s->cfg.sys.ctx);
    if (s->is_open && !s->paused) s->idle_since = s->cfg.sys.now_us(s->cfg.sys.ctx);
    s->is_open = false;
    s->cfg.sys.unlock_fn(s->cfg.sys.ctx);
}

static cart_err_t pcm_write(void *ctx, const int16_t *in, size_t frames)
{
    cart_speaker_t *s = (cart_speaker_t *)ctx;
    uint32_t to = atomic_load(&s->written);
    /* Up to the oldest frame that is not heard: turning off and on goes back there. */
    const uint32_t used = to - later(atomic_load(&s->heard), atomic_load(&s->floor));
    if ((uint64_t)frames * s->cfg.audio->rate / s->rate + 2u > CART_SPEAKER_RING - used) return CART_ERR_BUSY;
    while (frames != 0u) {
        const uint32_t room = CART_SPEAKER_TAPS + CART_SPEAKER_BLOCK - s->have;
        const uint32_t n = frames < room ? (uint32_t)frames : room;
        for (uint32_t i = 0u; i < n; ++i) {
            s->mono[s->have + i] = s->channels == 2u ? (int16_t)((in[2u * i] + in[2u * i + 1u]) / 2) : in[i];
        }
        in += n * s->channels;
        frames -= n;
        s->have += n;
        while ((s->at >> 32) + CART_SPEAKER_TAPS <= s->have) {
            s->ring[to++ % CART_SPEAKER_RING] = between(s, s->at);
            s->at += s->step;
        }
        const uint32_t next = (uint32_t)(s->at >> 32), done = next < s->have ? next : s->have;
        s->have -= done;
        s->at -= (uint64_t)done << 32;
        memmove(s->mono, s->mono + done, s->have * sizeof(s->mono[0]));
    }
    atomic_store(&s->written, to);
    const uint32_t dries = atomic_load(&s->dries);
    if (dries != s->dries_seen) atomic_fetch_add(&s->gaps, 1u);
    s->dries_seen = dries;
    return CART_OK;
}

static size_t pcm_queued(void *ctx)
{
    const cart_speaker_t *s = (const cart_speaker_t *)ctx;
    const uint32_t n = atomic_load(&s->written) - later(atomic_load(&s->heard), atomic_load(&s->floor));
    return (size_t)(((uint64_t)n * s->rate + s->cfg.audio->rate - 1u) / s->cfg.audio->rate);
}

static void pcm_pause(void *ctx, bool on)
{
    cart_speaker_t *s = (cart_speaker_t *)ctx;
    s->cfg.sys.lock_fn(s->cfg.sys.ctx);
    if (on && !s->paused) s->idle_since = s->cfg.sys.now_us(s->cfg.sys.ctx);
    s->paused = on;
    atomic_store(&s->halted, on);
    if (!on && s->is_open) (void)turn_on(s);
    s->cfg.sys.unlock_fn(s->cfg.sys.ctx);
}

static void pcm_clear(void *ctx) { drop((cart_speaker_t *)ctx); }

static void pcm_volume(void *ctx, uint32_t factor)
{
    atomic_store(&((cart_speaker_t *)ctx)->factor, factor < 256u ? factor : 256u);
}

cart_err_t cart_speaker_init(cart_speaker_t *s, const cart_speaker_cfg_t *cfg)
{
    memset(s, 0, sizeof(*s));
    if (!cfg->audio || cfg->audio->rate == 0u || cfg->audio->buffers == 0u ||
        cfg->audio->buffers > CART_SPEAKER_BUFFERS || !cfg->sys.now_us || !cfg->sys.lock_fn) return CART_ERR_INVALID;
    s->cfg = *cfg;
    atomic_store(&s->factor, 256u);
    return CART_OK;
}

cart_pcm_api_t cart_speaker_pcm(cart_speaker_t *s)
{
    return (cart_pcm_api_t){
        .ctx = s, .open = pcm_open, .close = pcm_close, .write = pcm_write, .queued = pcm_queued,
        .pause = pcm_pause, .clear = pcm_clear, .volume = pcm_volume
    };
}
