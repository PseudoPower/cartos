/* audio v1: the samples of a file, in order and without a gap, whatever the
 * applications do meanwhile. */
#include "cart_audio_v1.h"
#include "cart_posix.h"
#include "cart_sim_pcm.h"
#include "driver.h"
#include "mod_audio.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define RATE 8000u

static hl_env_t           env;
static cart_posix_hal_t   lock_only;
static cart_posix_files_t files;
static cart_sim_pcm_t     pcm;
static mod_audio_t       *mod;
static cart_service_t     svc;
static uint16_t           svc_id;
static char               dir[] = "/tmp/cartos-audio-XXXXXX";
static int16_t            tape[RATE * 60u];
static bool               failing;

static uint64_t virtual_now(void *ctx) { (void)ctx; return env.now_us; }
static void *alloc(void *ctx, size_t n) { (void)ctx; return failing ? NULL : hl_alloc(&env, n); }
static void dealloc(void *ctx, void *p) { (void)ctx; hl_free(&env, p); }

static void boot(uint64_t (*clock)(void *), void *clock_ctx, cart_notify_t notify, uint32_t background)
{
    hl_init(&env, &drv_registry, "home", "home");
    env.cfg.memory.background_pool_bytes = background;
    hl_create(&env);
    assert(cart_posix_hal_init(&lock_only, NULL, NULL) == CART_OK);
    cart_sys_hal_t sys = cart_posix_hal_interface(&lock_only);
    sys.alloc_fn = alloc;
    sys.free_fn = dealloc;
    if (clock == virtual_now) sys.now_us = virtual_now;
    cart_sim_pcm_init(&pcm, clock, clock_ctx);
    pcm.tape = tape;
    pcm.tape_cap = sizeof(tape) / sizeof(tape[0]);
    assert(cart_posix_files_init(&files, dir) == CART_OK);
    const mod_audio_cfg_t cfg = {
        .sys = &sys, .files = cart_posix_files_interface(&files), .pcm = cart_sim_pcm_interface(&pcm),
        .notify = notify, .volume = 100u
    };
    assert(mod_audio_create(&cfg, &mod) == CART_OK);
    svc = mod_audio_service(mod);
    hl_register(&env, &svc, &svc_id);
    drv_begin(&env, CART_AUDIO_SERVICE);
    hl_start(&env, "home");
}

static void boot_virtual(void) { boot(virtual_now, NULL, (cart_notify_t){0}, 256u * KIB); }

static void finish(void)
{
    cart_host_shutdown(env.host);
    mod_audio_destroy(mod);
    assert(atomic_load(&pcm.opens) == atomic_load(&pcm.closes));
    cart_posix_files_deinit(&files);
    cart_posix_hal_deinit(&lock_only);
    hl_finish(&env);
}

/* Runs the worker by the virtual clock. The host is pumped only if asked. */
static void pass(uint32_t ms, bool pump)
{
    const uint64_t end = env.now_us + 1000u * (uint64_t)ms;
    while (env.now_us < end) {
        const uint32_t wait = mod_audio_work(mod);
        if (pump) (void)hl_settle(&env);
        env.now_us += wait < 5000u ? wait : 5000u;
    }
}

static cart_err_t op(uint16_t code, const uint8_t *req, size_t len)
{
    const cart_err_t err = drv_call(code, req, len, NULL, NULL);
    while (mod_audio_work(mod) == CART_WORK_NOW) {}
    return err;
}

static cart_err_t play(const char *uri, uint32_t *track)
{
    uint8_t req[64], resp[4];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_audio_play_encode(&w, uri, strlen(uri));
    size_t len = sizeof(resp);
    const cart_err_t err = drv_call(CART_AUDIO_OP_PLAY, req, w.len, resp, &len);
    if (err == CART_OK) {
        cart_rd_t r = cart_rd_init(resp, len);
        *track = cart_rd_u32(&r);
    }
    return err;
}

static cart_err_t seek(uint32_t ms)
{
    uint8_t req[4];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, ms);
    return op(CART_AUDIO_OP_SEEK, req, 4u);
}

static cart_audio_state_t state(void)
{
    uint8_t resp[CART_AUDIO_STATE_SIZE];
    size_t len = sizeof(resp);
    cart_audio_state_t s;
    assert(drv_call(CART_AUDIO_OP_GET_STATE, NULL, 0u, resp, &len) == CART_OK);
    assert(cart_audio_state_decode(resp, len, &s));
    return s;
}

static cart_audio_state_t heard(void)
{
    (void)hl_settle(&env);
    const cart_event_t *ev = drv_last(CART_EV_SERVICE);
    cart_audio_event_kind_t kind;
    cart_audio_state_t s;
    assert(ev && cart_audio_event_decode(ev, svc_id, &kind, &s));
    return s;
}

static uint32_t background(void)
{
    cart_mem_stats_t st;
    assert(cart_mem_snapshot(cart_host_memory(env.host), &st) == CART_OK);
    return st.background.reserved_bytes + st.background.committed_bytes;
}

static int16_t sample(uint32_t i) { return (int16_t)(i * 37u % 60001u - 30000u); }

static void put32(uint8_t *p, uint32_t v) { for (uint32_t i = 0u; i < 4u; ++i) p[i] = (uint8_t)(v >> (8u * i)); }

/* A WAV of sample(0..): mono, with an odd chunk in front of the data. */
static void wav(const char *name, uint32_t frames, uint16_t bits, uint16_t format, uint32_t claimed)
{
    char path[128];
    (void)snprintf(path, sizeof(path), "%s/%s", dir, name);
    const uint32_t bytes = bits / 8u;
    uint8_t h[56] = "RIFF....WAVELIST\x03\0\0\0abc\0" "fmt \x10\0\0\0";
    put32(h + 4, 48u + frames * bytes);
    put32(h + 32, format | 1u << 16u);
    put32(h + 36, RATE);
    put32(h + 40, RATE * bytes);
    put32(h + 44, bytes | (uint32_t)bits << 16u);
    memcpy(h + 48, "data", 4u);
    put32(h + 52, claimed);
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(h, 1u, sizeof(h), f) == sizeof(h));
    for (uint32_t i = 0u; i < frames; ++i) {
        const uint16_t s = (uint16_t)sample(i);
        const uint8_t b16[2] = {(uint8_t)s, (uint8_t)(s >> 8u)}, b24[3] = {0x55u, b16[0], b16[1]};
        const uint8_t b8 = (uint8_t)(b16[1] ^ 0x80u);
        assert(fwrite(bits == 8u ? &b8 : bits == 16u ? b16 : b24, 1u, bytes, f) == bytes);
    }
    assert(fclose(f) == 0);
}

/* The tape holds n frames of the file from this one on. */
static void expect_tape(size_t at, uint32_t from, uint32_t n)
{
    assert(pcm.tape_len >= at + n);
    for (uint32_t i = 0u; i < n; ++i) assert(tape[at + i] == sample(from + i));
}

static void test_a_track(void)
{
    boot_virtual();
    uint32_t track = 0u;
    assert(state().status == CART_AUDIO_IDLE && background() == 0u);
    assert(op(CART_AUDIO_OP_PAUSE, NULL, 0u) == CART_ERR_NOT_FOUND && seek(5u) == CART_ERR_NOT_FOUND);
    assert(play("five.wav", &track) == CART_OK && track == 1u);
    assert(state().status == CART_AUDIO_LOADING && background() == MOD_AUDIO_BYTES);
    pass(20u, true);
    assert(drv_events(CART_EV_SERVICE) == 2u); /* LOADING, PLAYING */
    cart_audio_state_t s = heard();
    assert(s.status == CART_AUDIO_PLAYING && s.track == 1u && s.duration_ms == 5000u);
    pass(2500u, true);
    s = state();
    assert(s.position_ms >= 2400u && s.position_ms <= 2530u);
    assert(drv_events(CART_EV_SERVICE) == 4u); /* and progress, once a second */
    pass(2700u, true);
    s = heard();
    assert(s.status == CART_AUDIO_ENDED && s.position_ms == 5000u);
    assert(pcm.tape_len == 5u * RATE && atomic_load(&pcm.gaps) == 0u && atomic_load(&pcm.frames) == 5u * RATE);
    expect_tape(0u, 0u, 5u * RATE);
    assert(background() == 0u && atomic_load(&pcm.closes) == 1u);
    assert(mod_audio_work(mod) == CART_WORK_IDLE);
    finish();
}

static void test_controls(void)
{
    boot_virtual();
    uint32_t track = 0u;
    assert(play("five.wav", &track) == CART_OK);
    pass(1000u, true);
    assert(op(CART_AUDIO_OP_PAUSE, NULL, 0u) == CART_OK && op(CART_AUDIO_OP_PAUSE, NULL, 0u) == CART_OK);
    const uint32_t at = state().position_ms;
    const unsigned long long played = atomic_load(&pcm.frames);
    pass(3000u, true);
    assert(heard().status == CART_AUDIO_PAUSED && state().position_ms == at);
    assert(atomic_load(&pcm.frames) <= played + RATE / 100u && background() == MOD_AUDIO_BYTES);
    assert(mod_audio_work(mod) == CART_WORK_IDLE);
    assert(op(CART_AUDIO_OP_RESUME, NULL, 0u) == CART_OK);
    pass(500u, true);
    assert(state().position_ms >= at + 400u && atomic_load(&pcm.gaps) == 0u);
    expect_tape(0u, 0u, (uint32_t)pcm.tape_len); /* nothing lost */

    size_t before = pcm.tape_len;
    assert(seek(4000u) == CART_OK && state().position_ms >= 4000u && state().position_ms <= 4010u);
    expect_tape(before, 4u * RATE, 1000u);
    assert(op(CART_AUDIO_OP_PAUSE, NULL, 0u) == CART_OK && seek(1000u) == CART_OK);
    assert(state().position_ms == 1000u);
    before = pcm.tape_len;
    assert(op(CART_AUDIO_OP_RESUME, NULL, 0u) == CART_OK);
    expect_tape(before, RATE, 1000u);

    const uint8_t half[4] = {50u, 0u, 0u, 0u}, loud[4] = {101u, 0u, 0u, 0u};
    assert(op(CART_AUDIO_OP_SET_VOLUME, loud, 4u) == CART_ERR_INVALID);
    assert(op(CART_AUDIO_OP_SET_VOLUME, half, 4u) == CART_OK);
    pass(600u, true);
    int32_t peak = 0;
    for (size_t i = pcm.tape_len - 1500u; i < pcm.tape_len; ++i) peak = abs(tape[i]) > peak ? abs(tape[i]) : peak;
    assert(peak > 7000 && peak <= 7500); /* a quarter of 30000 */

    /* A new track replaces the old one without a second charge. */
    assert(play("late.wav", &track) == CART_OK && track == 2u && background() == MOD_AUDIO_BYTES);
    pass(100u, true);
    assert(state().track == 2u && state().status == CART_AUDIO_PLAYING && state().volume == 50u);
    assert(op(CART_AUDIO_OP_STOP, NULL, 0u) == CART_OK && background() == 0u);
    assert(heard().status == CART_AUDIO_IDLE && atomic_load(&pcm.closes) == 2u);
    assert(op(CART_AUDIO_OP_STOP, NULL, 0u) == CART_OK);
    assert(play("five.wav", &track) == CART_OK); /* left playing: destroy cleans up */
    pass(100u, true);
    finish();
}

static void test_formats_and_errors(void)
{
    static const struct { const char *name; cart_err_t err; } cases[] = {
        {"none.wav", CART_ERR_NOT_FOUND}, {"../x.wav", CART_ERR_DENIED}, {"junk.wav", CART_ERR_FAULT},
        {"float.wav", CART_ERR_VERSION}, {"empty.wav", CART_ERR_FAULT},
        {"b8.wav", CART_OK}, {"b24.wav", CART_OK}, {"stream.wav", CART_OK}
    };
    boot_virtual();
    for (uint32_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        uint32_t track = 0u;
        pcm.tape_len = 0u;
        assert(play(cases[i].name, &track) == CART_OK);
        pass(20u, true);
        const cart_audio_state_t s = heard();
        assert(s.track == track && s.error == (int32_t)cases[i].err);
        assert(s.status == (cases[i].err == CART_OK ? CART_AUDIO_PLAYING : CART_AUDIO_ERROR));
        if (cases[i].err != CART_OK) {
            assert(background() == 0u);
            continue;
        }
        assert(s.duration_ms == 1000u);
        pass(1200u, true);
        assert(state().status == CART_AUDIO_ENDED && pcm.tape_len == RATE);
        for (uint32_t k = 0u; k < RATE; ++k) assert(abs(tape[k] - sample(k)) < (i == 5u ? 256 : 1));
    }
    finish();

    boot(virtual_now, NULL, (cart_notify_t){0}, MOD_AUDIO_BYTES - 1u);
    uint32_t track = 0u;
    assert(play("five.wav", &track) == CART_ERR_QUOTA && state().status == CART_AUDIO_IDLE);
    finish();
    boot_virtual();
    failing = true;
    assert(play("five.wav", &track) == CART_ERR_NOMEM && background() == 0u);
    failing = false;
    finish();
}

/* A busy application loses no state change: the news waits for room. */
static void test_full_queue(void)
{
    boot_virtual();
    uint32_t track = 0u;
    assert(play("five.wav", &track) == CART_OK);
    const cart_event_t noise = {.type = CART_EV_TIMER, .target_app_gen = cart_host_app_gen(env.host)};
    while (cart_post_event(env.host, &noise) == CART_OK) {}
    pass(200u, false);
    assert(atomic_load(&pcm.frames) > 0u); /* playing all the same */
    pass(100u, true);
    assert(heard().status == CART_AUDIO_PLAYING && atomic_load(&pcm.gaps) == 0u);
    finish();
}

/* Real threads and the real clock: switching applications is not heard. */
static uint64_t real_now(void *ctx)
{
    const cart_sys_hal_t hal = cart_posix_hal_interface((cart_posix_hal_t *)ctx);
    return hal.now_us(hal.ctx);
}

static void test_switching(void)
{
    cart_worker_t worker;
    assert(cart_worker_init(&worker) == CART_OK);
    boot(real_now, &lock_only, (cart_notify_t){cart_worker_notify, &worker}, 256u * KIB);
    assert(cart_worker_start(&worker, mod_audio_work, mod) == CART_OK);
    uint32_t track = 0u;
    assert(play("five.wav", &track) == CART_OK);
    for (uint32_t i = 0u; i < 100u; ++i) {
        drv_launch(i % 2u ? "home" : "b");
        (void)usleep(10000);
    }
    const cart_audio_state_t s = state();
    assert(s.status == CART_AUDIO_PLAYING && s.track == track && s.position_ms > 500u);
    assert(atomic_load(&pcm.gaps) == 0u);
    for (uint32_t i = 0u; i < 50u; ++i) { /* and every order of things */
        assert(play("five.wav", &track) == CART_OK);
        (void)usleep(i * 20u);
        (void)drv_call(i % 2u ? CART_AUDIO_OP_STOP : CART_AUDIO_OP_PAUSE, NULL, 0u, NULL, NULL);
    }
    assert(drv_call(CART_AUDIO_OP_STOP, NULL, 0u, NULL, NULL) == CART_OK);
    for (uint32_t i = 0u; background() != 0u; ++i) {
        assert(i < 2000u);
        (void)usleep(1000);
    }
    cart_host_shutdown(env.host);
    cart_worker_deinit(&worker);
    finish();
}

int main(void)
{
    static const char *const names[] = {"five.wav", "late.wav", "junk.wav", "float.wav", "empty.wav", "b8.wav",
                                        "b24.wav", "stream.wav"};
    assert(mkdtemp(dir));
    wav(names[0], 5u * RATE, 16u, 1u, 10u * RATE);
    wav(names[1], 5u * RATE, 16u, 1u, 10u * RATE);
    wav(names[3], RATE, 16u, 3u, 2u * RATE);
    wav(names[4], 0u, 16u, 1u, 0u);
    wav(names[5], RATE, 8u, 1u, RATE);
    wav(names[6], RATE, 24u, 1u, 3u * RATE);
    wav(names[7], RATE, 16u, 1u, UINT32_MAX);
    char path[128];
    (void)snprintf(path, sizeof(path), "%s/%s", dir, names[2]);
    FILE *f = fopen(path, "wb");
    assert(f && fputs("RIFF but nothing of the sort follows here", f) >= 0 && fclose(f) == 0);

    test_a_track();
    test_controls();
    test_formats_and_errors();
    test_full_queue();
    test_switching();

    for (uint32_t i = 0u; i < sizeof(names) / sizeof(names[0]); ++i) {
        (void)snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        assert(unlink(path) == 0);
    }
    assert(rmdir(dir) == 0);
    return 0;
}
