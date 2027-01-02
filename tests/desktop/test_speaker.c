/* The speaker port on a board that is none: what would be heard is recorded. */
#include "cart_speaker.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#undef NDEBUG
#include <assert.h>

#define RATE    16000u
#define FRAMES  320u
#define BUFFERS 4u
#define PI      3.14159265358979

static struct {
    bsp_audio_fill_cb_t fill;
    void *user;
    int16_t dma[BUFFERS][FRAMES];
    uint32_t next, starts;
    bool no_clock;
    uint64_t us;
    int held, locked;
    int16_t *heard;
    size_t n;
} x;
static cart_speaker_t s;

static bsp_err_t start(void *ctx, bsp_audio_fill_cb_t fill, void *user)
{
    (void)ctx;
    assert(!x.fill && x.held == 1);
    if (x.no_clock) return BSP_ERR_TIMEOUT;
    memset(x.dma, 0, sizeof(x.dma));
    x.fill = fill;
    x.user = user;
    x.next = 0u;
    ++x.starts;
    return BSP_OK;
}
static bsp_err_t stop(void *ctx) { (void)ctx; x.fill = NULL; return BSP_OK; }

/* 20 ms */
static void tick(void)
{
    x.us += 20000u;
    if (!x.fill) return;
    memcpy(x.heard + x.n, x.dma[x.next], sizeof(x.dma[0]));
    x.n += FRAMES;
    x.fill(x.user, x.dma[x.next], FRAMES);
    x.next = (x.next + 1u) % BUFFERS;
}

static bool enter(void *ctx) { (void)ctx; ++x.held; return true; }
static void leave(void *ctx) { (void)ctx; --x.held; }
static uint64_t now(void *ctx) { (void)ctx; return x.us; }
static void lock(void *ctx) { (void)ctx; assert(x.locked++ == 0); }
static void unlock(void *ctx) { (void)ctx; assert(--x.locked == 0); }

static const bsp_audio_ops_t ops = {start, stop};
static const bsp_audio_t board = {&ops, NULL, RATE, BUFFERS};

static cart_pcm_api_t fresh(void)
{
    free(x.heard);
    memset(&x, 0, sizeof(x));
    x.heard = (int16_t *)calloc(RATE * 20u, sizeof(int16_t));
    const cart_speaker_cfg_t cfg = {
        .sys = {.now_us = now, .lock_fn = lock, .unlock_fn = unlock}, .audio = &board,
        .running = {enter, leave, NULL}, .linger_ms = 1000u
    };
    assert(x.heard && cart_speaker_init(&s, &cfg) == CART_OK);
    return cart_speaker_pcm(&s);
}

/* Plays seconds of a tone in pieces of an MP3 frame, keeping 300 ms queued. */
static void play(const cart_pcm_api_t *p, uint32_t rate, uint16_t ch, double hz, double level, uint32_t ms)
{
    static int16_t buf[1152 * 2];
    const uint32_t all = (uint32_t)((uint64_t)rate * ms / 1000u);
    uint32_t at = 0u;
    while (at < all || p->queued(p->ctx) != 0u) {
        while (at < all && p->queued(p->ctx) < rate * 3u / 10u) {
            const uint32_t n = all - at < 1152u ? all - at : 1152u;
            for (uint32_t i = 0u; i < n; ++i) {
                const int16_t v = (int16_t)lrint(level * sin(2.0 * PI * hz * (at + i) / rate));
                for (uint16_t c = 0u; c < ch; ++c) buf[i * ch + c] = v;
            }
            assert(p->write(p->ctx, buf, n) == CART_OK);
            at += n;
        }
        tick();
    }
}

/* How much of hz is in the middle of what was heard, and how much is anything else. */
static void measure(double hz, double *tone, double *rest)
{
    size_t from = 0u, to = x.n;
    while (from < to && x.heard[from] == 0) ++from;
    while (to > from && x.heard[to - 1u] == 0) --to;
    from += 400u;
    to -= 400u;
    const size_t n = (to - from) / 1600u * 1600u; /* whole periods of multiples of 10 Hz */
    double c = 0.0, d = 0.0, all = 0.0;
    for (size_t i = 0u; i < n; ++i) {
        const double v = x.heard[from + i], w = 2.0 * PI * hz * (double)i / RATE;
        c += v * cos(w);
        d += v * sin(w);
        all += v * v;
    }
    const double power = 2.0 * (c * c + d * d) / ((double)n * (double)n);
    *tone = sqrt(2.0 * power);
    *rest = sqrt(fmax(all / (double)n - power, 0.0));
}

static void test_rates(void)
{
    static const uint32_t rate[] = {8000u, 11025u, 16000u, 22050u, 24000u, 32000u, 44100u, 48000u};
    for (size_t i = 0u; i < sizeof(rate) / sizeof(rate[0]); ++i) {
        const cart_pcm_api_t p = fresh();
        assert(p.open(p.ctx, rate[i], (uint16_t)(1u + i % 2u)) == CART_OK);
        play(&p, rate[i], (uint16_t)(1u + i % 2u), 1000.0, 20000.0, 1500u);
        p.close(p.ctx);
        double tone, rest;
        measure(1000.0, &tone, &rest);
        assert(fabs(tone - 20000.0) < 200.0 && rest < 60.0); /* -47 dB and better */
        size_t from = 0u, to = x.n;
        while (x.heard[from] == 0) ++from;
        while (x.heard[to - 1u] == 0) --to;
        assert(to - from > RATE * 3u / 2u - 120u && to - from < RATE * 3u / 2u + 20u); /* as long as it should be */
        assert(atomic_load(&s.gaps) == 0u);
    }
    /* What 16 kHz cannot carry is silent instead of coming back as another tone. */
    const cart_pcm_api_t p = fresh();
    assert(p.open(p.ctx, 44100u, 2u) == CART_OK);
    play(&p, 44100u, 2u, 10000.0, 20000.0, 1000u);
    double tone, rest;
    measure(6000.0, &tone, &rest);
    assert(tone < 60.0 && rest < 100.0);
}

static void test_loud(void)
{
    const cart_pcm_api_t p = fresh();
    static int16_t buf[1024];
    for (size_t i = 0u; i < 1024u; ++i) buf[i] = i / 50u % 2u ? INT16_MAX : INT16_MIN; /* overshoots */
    assert(p.open(p.ctx, 44100u, 1u) == CART_OK && p.write(p.ctx, buf, 1024u) == CART_OK);
    for (int i = 0; i < 10; ++i) tick();
    bool wraps = false;
    for (size_t i = 1u; i < x.n; ++i) wraps = wraps || abs(x.heard[i] - x.heard[i - 1u]) > 60000;
    assert(!wraps);
}

static void test_queue(void)
{
    const cart_pcm_api_t p = fresh();
    static int16_t buf[30000];
    for (size_t i = 0u; i < 30000u; ++i) buf[i] = 1000;
    assert(p.open(p.ctx, 7999u, 1u) == CART_ERR_VERSION && p.open(p.ctx, 44100u, 3u) == CART_ERR_VERSION);
    assert(p.open(p.ctx, 44100u, 1u) == CART_OK && p.open(p.ctx, 44100u, 1u) == CART_ERR_BUSY);
    for (int i = 0; i < 3; ++i) assert(p.write(p.ctx, buf, 30000u) == CART_OK);
    const size_t all = p.queued(p.ctx);
    assert(all > 89900u && all <= 90000u);
    assert(p.write(p.ctx, buf, 30000u) == CART_ERR_BUSY && p.queued(p.ctx) == all);
    for (uint32_t i = 0u; i < BUFFERS; ++i) tick();
    assert(p.queued(p.ctx) == all); /* so far only the silence before it was heard */
    tick();
    assert(p.queued(p.ctx) < all && abs(x.heard[x.n - 1u] - 1000) <= 1);
    p.volume(p.ctx, 64u); /* what is queued too */
    for (uint32_t i = 0u; i <= BUFFERS; ++i) tick();
    assert(abs(x.heard[x.n - 1u] - 250) <= 1);
    p.clear(p.ctx);
    assert(p.queued(p.ctx) == 0u);
    for (uint32_t i = 0u; i < BUFFERS; ++i) tick();
    const size_t n = x.n;
    tick();
    for (size_t i = n; i < x.n; ++i) assert(x.heard[i] == 0);
    assert(atomic_load(&s.gaps) == 0u); /* dropping is not running dry */
    assert(p.write(p.ctx, buf, 1000u) == CART_OK);
    for (uint32_t i = 0u; i < 15u; ++i) {
        tick();
        assert(p.queued(p.ctx) > 950u); /* waits for more, which would be heard right after */
    }
    while (p.queued(p.ctx) != 0u) tick(); /* but not for ever */
    assert(atomic_load(&s.gaps) == 0u);
    assert(p.write(p.ctx, buf, 1000u) == CART_OK && atomic_load(&s.gaps) == 1u);
}

static void test_rest(void)
{
    const cart_pcm_api_t p = fresh();
    static int16_t ramp[6400];
    for (int i = 0; i < 6400; ++i) ramp[i] = (int16_t)(i + 1000);
    assert(cart_speaker_rest(&s, false) == UINT32_MAX && !x.fill);
    assert(p.open(p.ctx, RATE, 1u) == CART_OK && x.held == 1);
    assert(p.write(p.ctx, ramp, 6400u) == CART_OK);
    for (int i = 0; i < 8; ++i) tick();
    for (int i = 0; i < 100; ++i) assert(cart_speaker_rest(&s, false) == UINT32_MAX); /* playing */
    p.pause(p.ctx, true);
    tick();
    assert(x.fill && cart_speaker_rest(&s, false) == 980u);
    for (int i = 0; i < 49; ++i) tick();
    assert(cart_speaker_rest(&s, false) == UINT32_MAX && !x.fill && x.held == 0);
    /* Goes on where it was, and everything is heard once. */
    p.pause(p.ctx, false);
    assert(x.fill && x.held == 1 && x.starts == 2u);
    while (p.queued(p.ctx) != 0u) tick();
    int last = 0;
    size_t count = 0u;
    for (size_t i = 0u; i < x.n; ++i) {
        if (x.heard[i] < 1100 || x.heard[i] > 7200) continue;
        assert(last == 0 || abs(x.heard[i] - last - 1) <= 1);
        last = x.heard[i];
        ++count;
    }
    assert(count > 6090u && count < 6110u);
    /* Turned off at once while it plays, as before sleep, then stuck without a clock. */
    assert(p.write(p.ctx, ramp, 6400u) == CART_OK);
    (void)cart_speaker_rest(&s, true);
    assert(!x.fill && x.held == 0);
    p.close(p.ctx);
    assert(p.queued(p.ctx) == 0u);
    x.no_clock = true;
    assert(p.open(p.ctx, RATE, 1u) == CART_ERR_IO && x.held == 0);
    x.no_clock = false;
    assert(p.open(p.ctx, RATE, 1u) == CART_OK && x.held == 1);
    p.close(p.ctx);
    assert(cart_speaker_rest(&s, false) == 1000u);
    assert(p.open(p.ctx, RATE, 1u) == CART_OK && x.starts == 3u); /* the next track, without going off */
}

int main(void)
{
    test_rates();
    test_loud();
    test_queue();
    test_rest();
    free(x.heard);
    return 0;
}
