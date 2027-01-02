/* audio v1: the samples of a file, in order and without a gap, whatever the
 * applications do meanwhile. */
#include "nap.h"
#include "cart_audio_v1.h"
#include "cart_posix.h"
#include "cart_sim_pcm.h"
#include "driver.h"
#include "mod_audio.h"
#include "mp3_gen.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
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
static int16_t            tape[48000u * 10u];
static bool               failing, small;
static uint8_t            image[2u << 20u];
static mod_audio_place_t  place; /* what a device would keep */
static uint32_t           saves;
static bool               keeping;

static bool load_place(void *ctx, mod_audio_place_t *out) { (void)ctx; *out = place; return place.uri_len != 0u; }
static void save_place(void *ctx, const mod_audio_place_t *p, bool new_uri)
{
    (void)ctx;
    assert(new_uri || (p->uri_len == place.uri_len && memcmp(p->uri, place.uri, p->uri_len) == 0));
    place.position_ms = p->position_ms;
    place.duration_ms = p->duration_ms;
    place.uri_len = p->uri_len;
    memcpy(place.uri, p->uri, p->uri_len);
    ++saves;
}

static bool     output_has_volume;
static uint32_t factor;
static void set_factor(void *ctx, uint32_t f) { (void)ctx; factor = f; }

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
    cart_pcm_api_t out = cart_sim_pcm_interface(&pcm);
    if (output_has_volume) out.volume = set_factor;
    const mod_audio_cfg_t cfg = {
        .sys = &sys, .files = cart_posix_files_interface(&files), .pcm = out,
        .dirs = cart_posix_dirs_interface(&files),
        .keep = {.load = keeping ? load_place : NULL, .save = keeping ? save_place : NULL},
        .notify = notify, .volume = 100u,
        .bytes = small ? MOD_AUDIO_MIN_BYTES : 0u, .queue_ms = small ? 100u : 0u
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

static cart_err_t play_as(uint16_t code, const char *uri, uint32_t *track)
{
    uint8_t req[64], resp[4];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_audio_play_encode(&w, uri, strlen(uri));
    size_t len = sizeof(resp);
    const cart_err_t err = drv_call(code, req, w.len, resp, &len);
    if (err == CART_OK) {
        cart_rd_t r = cart_rd_init(resp, len);
        *track = cart_rd_u32(&r);
    }
    return err;
}

static cart_err_t play(const char *uri, uint32_t *track) { return play_as(CART_AUDIO_OP_PLAY, uri, track); }

static cart_err_t step(int32_t way)
{
    uint8_t req[4];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_i32(&w, way);
    return op(CART_AUDIO_OP_STEP, req, 4u);
}

static bool named(const char *name)
{
    static uint8_t resp[CART_AUDIO_PLAY_MAX];
    size_t len = sizeof(resp);
    const uint8_t *uri;
    uint16_t n;
    return drv_call(CART_AUDIO_OP_GET_URI, NULL, 0u, resp, &len) == CART_OK &&
           cart_audio_play_decode(resp, len, &uri, &n) && n == strlen(name) && memcmp(uri, name, n) == 0;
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

static void test_volume_of_the_output(void)
{
    output_has_volume = true;
    boot_virtual();
    uint32_t track = 0u;
    assert(play("five.wav", &track) == CART_OK);
    pass(500u, true);
    const uint8_t half[4] = {50u, 0u, 0u, 0u};
    assert(factor == 256u && op(CART_AUDIO_OP_SET_VOLUME, half, 4u) == CART_OK && factor == 64u);
    pass(500u, true);
    expect_tape(0u, 0u, (uint32_t)pcm.tape_len); /* as in the file */
    output_has_volume = false;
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

static void save(const char *name, size_t n)
{
    char path[128];
    (void)snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(image, 1u, n, f) == n && fclose(f) == 0);
}

/* Mean height of ms of the tape from there on, both in the time of the tape. */
static uint32_t loudness(uint32_t rate, uint32_t channels, uint32_t from_ms, uint32_t ms)
{
    const size_t from = (size_t)rate * from_ms / 1000u * channels, n = (size_t)rate * ms / 1000u * channels;
    assert(from + n <= pcm.tape_len);
    uint64_t sum = 0u;
    for (size_t i = from; i < from + n; ++i) sum += (uint64_t)abs(tape[i]);
    return (uint32_t)(sum / n);
}

static bool near(uint32_t a, uint32_t b, uint32_t by) { return a <= b + by && b <= a + by; }

/* Every kind of file: 4 s, loud from 2 to 3 s. */
static void test_mp3(void)
{
    static const gen_mp3_t cases[] = {
        {.rate = 44100u, .channels = 2u, .kbps = 128u},
        {.rate = 44100u, .channels = 2u, .kbps = 64u, .kbps_loud = 320u, .index = GEN_XING, .id3v2 = 70000u},
        {.rate = 48000u, .channels = 1u, .kbps = 64u, .kbps_loud = 192u, .index = GEN_VBRI, .id3v1 = true},
        {.rate = 32000u, .channels = 2u, .kbps = 320u, .reservoir = true, .ape = true, .id3v1 = true},
        {.rate = 24000u, .channels = 1u, .kbps = 80u, .crc = true, .id3v2 = 1u},
        {.rate = 22050u, .channels = 2u, .kbps = 64u, .index = GEN_XING_BARE, .reservoir = true},
        {.rate = 8000u, .channels = 1u, .kbps = 64u, .index = GEN_XING, .crc = true}
    };
    boot_virtual();
    for (uint32_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        gen_mp3_t g = cases[i];
        const uint32_t per = gen_frame_samples(&g);
        g.frames = 4u * g.rate / per;
        g.loud_from = g.frames / 2u;
        g.loud_to = g.frames * 3u / 4u;
        save("song.mp3", gen_mp3(&g, image, sizeof(image)));
        const uint32_t ms = (uint32_t)((uint64_t)g.frames * per * 1000u / g.rate);
        uint32_t track = 0u;
        pcm.tape_len = 0u;
        assert(play("song.mp3", &track) == CART_OK);
        pass(ms + 400u, true);
        cart_audio_state_t s = state();
        assert(s.status == CART_AUDIO_ENDED && near(s.duration_ms, ms, 2u));
        assert(pcm.rate == 0u && pcm.channels == g.channels && atomic_load(&pcm.gaps) == 0u);
        assert(pcm.tape_len == (size_t)g.frames * per * g.channels); /* all of it, tags unheard */
        assert(loudness(g.rate, g.channels, 1000u, 800u) == 0u && loudness(g.rate, g.channels, 2200u, 600u) > 500u);
        assert(loudness(g.rate, g.channels, 3300u, 400u) == 0u);

        /* Into the loud part and out of it again. */
        assert(play("song.mp3", &track) == CART_OK);
        pass(100u, true);
        pcm.tape_len = 0u;
        assert(seek(2500u) == CART_OK);
        pass(200u, true);
        assert(near(state().position_ms, 2700u, 20u) && loudness(g.rate, g.channels, 100u, 150u) > 500u);
        pcm.tape_len = 0u;
        assert(seek(500u) == CART_OK);
        pass(200u, true);
        assert(loudness(g.rate, g.channels, 100u, 150u) == 0u);
        assert(seek(ms - 200u) == CART_OK);
        pass(500u, true);
        s = state();
        assert(s.status == CART_AUDIO_ENDED && s.position_ms == s.duration_ms);
    }
    finish();
}

/* What is broken is skipped and the music goes on. */
static void test_broken_mp3(void)
{
    gen_mp3_t g = {.rate = 44100u, .channels = 2u, .frames = 150u, .loud_from = 100u, .loud_to = 150u, .kbps = 128u};
    const size_t size = gen_mp3(&g, image, sizeof(image));
    uint32_t track = 0u;
    boot_virtual();
    for (size_t i = 20000u; i < 30000u; ++i) image[i] = (uint8_t)(i * 151u >> 3u);
    save("song.mp3", size);
    assert(play("song.mp3", &track) == CART_OK);
    pass(4500u, true);
    assert(state().status == CART_AUDIO_ENDED && atomic_load(&pcm.gaps) == 0u);
    const size_t whole = (size_t)g.frames * 1152u * 2u;
    assert(pcm.tape_len < whole && pcm.tape_len > whole * 8u / 10u);
    assert(loudness(44100u, 2u, (uint32_t)(pcm.tape_len / 2u * 1000u / 44100u) - 900u, 800u) > 500u);

    /* Cut off in the middle, with a header that promises more. */
    g.index = GEN_XING;
    const size_t full = gen_mp3(&g, image, sizeof(image));
    save("song.mp3", full / 2u);
    pcm.tape_len = 0u;
    assert(play("song.mp3", &track) == CART_OK);
    pass(3000u, true);
    assert(state().status == CART_AUDIO_ENDED && pcm.tape_len > whole * 4u / 10u && pcm.tape_len < whole * 6u / 10u);

    /* One frame is a file. A megabyte of nothing behind it ends, too. */
    g = (gen_mp3_t){.rate = 44100u, .channels = 1u, .frames = 1u, .kbps = 128u};
    save("song.mp3", gen_mp3(&g, image, sizeof(image)));
    pcm.tape_len = 0u;
    assert(play("song.mp3", &track) == CART_OK);
    pass(100u, true);
    assert(state().status == CART_AUDIO_ENDED && pcm.tape_len == 1152u);
    g.frames = 20u;
    (void)gen_mp3(&g, image, sizeof(image));
    save("song.mp3", 1u << 20u);
    pcm.tape_len = 0u;
    assert(play("song.mp3", &track) == CART_OK);
    pass(4000u, true);
    assert(state().status == CART_AUDIO_ENDED && pcm.tape_len >= 19u * 1152u);

    /* Nothing but a tag, or a tag longer than the file. */
    g.id3v2 = 3000u;
    (void)gen_mp3(&g, image, sizeof(image));
    for (size_t n = 3010u; n >= 1505u; n -= 1505u) {
        save("song.mp3", n);
        assert(play("song.mp3", &track) == CART_OK);
        pass(50u, true);
        assert(state().status == CART_AUDIO_ERROR && state().error == CART_ERR_FAULT && background() == 0u);
    }
    finish();
}

/* The budget of a small device, and a service that remembers what it plays. */
static void test_small_budget(void)
{
    boot_virtual();
    static uint8_t resp[CART_AUDIO_PLAY_MAX];
    size_t len = sizeof(resp);
    assert(drv_call(CART_AUDIO_OP_GET_URI, NULL, 0u, resp, &len) == CART_ERR_NOT_FOUND);
    uint32_t track = 0u;
    assert(play("five.wav", &track) == CART_OK);
    len = sizeof(resp);
    assert(drv_call(CART_AUDIO_OP_GET_URI, NULL, 0u, resp, &len) == CART_OK);
    const uint8_t *uri;
    uint16_t n;
    assert(cart_audio_play_decode(resp, len, &uri, &n) && n == 8u && memcmp(uri, "five.wav", 8u) == 0);
    len = 8u;
    assert(drv_call(CART_AUDIO_OP_GET_URI, NULL, 0u, resp, &len) == CART_ERR_OVERFLOW);
    char title[8];
    mod_audio_name(mod, title, sizeof(title));
    assert(strcmp(title, "five") == 0);
    mod_audio_name(mod, title, 3u);
    assert(strcmp(title, "fi") == 0);
    finish();

    cart_sys_hal_t sys = {0};
    mod_audio_cfg_t cfg = {.sys = &sys, .files = cart_posix_files_interface(&files),
                           .pcm = cart_sim_pcm_interface(&pcm), .bytes = MOD_AUDIO_MIN_BYTES - 1u};
    assert(mod_audio_create(&cfg, &mod) == CART_ERR_INVALID);
    small = true;
    boot(virtual_now, NULL, (cart_notify_t){0}, MOD_AUDIO_MIN_BYTES);
    assert(play("five.wav", &track) == CART_OK && background() == MOD_AUDIO_MIN_BYTES);
    pass(1000u, true);
    assert(pcm.queue >= RATE / 20u && pcm.queue <= RATE / 10u + 1152u && atomic_load(&pcm.gaps) == 0u);
    small = false;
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
        nap_us(10000);
    }
    const cart_audio_state_t s = state();
    assert(s.status == CART_AUDIO_PLAYING && s.track == track && s.position_ms > 500u);
    assert(atomic_load(&pcm.gaps) == 0u);
    for (uint32_t i = 0u; i < 50u; ++i) { /* and every order of things */
        assert(play("five.wav", &track) == CART_OK);
        nap_us(i * 20u);
        (void)drv_call(i % 2u ? CART_AUDIO_OP_STOP : CART_AUDIO_OP_PAUSE, NULL, 0u, NULL, NULL);
    }
    assert(drv_call(CART_AUDIO_OP_STOP, NULL, 0u, NULL, NULL) == CART_OK);
    for (uint32_t i = 0u; background() != 0u; ++i) {
        assert(i < 2000u);
        nap_us(1000);
    }
    cart_host_shutdown(env.host);
    cart_worker_deinit(&worker);
    finish();
}

/* album: 2 a, 3 broken, 4 broken, 10 b, not music, a folder. All of it with the
 * host standing still: nobody in front has a part in it. */
static void test_folder(void)
{
    static const char *const songs[] = {"album/2 a.wav", "album/10 b.WAV"};
    static const char *const other[] = {"album/3 x.wav", "album/4 x.mp3", "album/1 notes.txt", "album/.5.wav"};
    char path[160];
    (void)snprintf(path, sizeof(path), "%s/album", dir);
    assert(mkdir(path, 0700) == 0);
    (void)snprintf(path, sizeof(path), "%s/album/5 folder.wav", dir);
    assert(mkdir(path, 0700) == 0);
    wav(songs[0], RATE, 16u, 1u, 2u * RATE);
    wav(songs[1], RATE, 16u, 1u, 2u * RATE);
    memset(image, 'x', 100u);
    for (uint32_t i = 0u; i < 4u; ++i) save(other[i], 100u);

    uint32_t track = 0u;
    boot_virtual();
    assert(step(1) == CART_ERR_NOT_FOUND);
    assert(play_as(CART_AUDIO_OP_PLAY_FOLDER, songs[0], &track) == CART_OK && track == 1u);
    pass(500u, false);
    assert(state().status == CART_AUDIO_PLAYING && state().skipped == 0u);
    pass(700u, false);
    cart_audio_state_t s = state();
    assert(s.status == CART_AUDIO_PLAYING && s.track == 4u && s.skipped == 2u && named(songs[1]));
    assert(background() == MOD_AUDIO_BYTES);
    pass(1200u, false);
    s = state();
    assert(s.status == CART_AUDIO_ENDED && s.track == 4u && background() == 0u);
    expect_tape(0u, 0u, RATE);
    expect_tape(RATE, 0u, RATE);
    /* Nothing after the last one, and that costs nothing. Back over the damage. */
    assert(step(1) == CART_OK && state().status == CART_AUDIO_ENDED && state().track == 4u && background() == 0u);
    assert(step(-1) == CART_OK);
    pass(50u, false);
    assert(named(songs[0]) && state().status == CART_AUDIO_PLAYING && state().skipped == 2u);
    assert(step(-1) == CART_OK && state().status == CART_AUDIO_PLAYING && named(songs[0]));
    assert(op(CART_AUDIO_OP_STOP, NULL, 0u) == CART_OK && background() == 0u);
    /* Two at once, also from silence. */
    mod_audio_step(mod, env.host, 1);
    mod_audio_step(mod, env.host, 1);
    while (mod_audio_work(mod) == CART_WORK_NOW) {}
    assert(named("album/4 x.mp3") || named(songs[1]));
    pass(50u, false);
    assert(named(songs[1]) && state().status == CART_AUDIO_PLAYING);
    /* What was picked itself is not passed over, and plain PLAY stays alone. */
    assert(play_as(CART_AUDIO_OP_PLAY_FOLDER, other[0], &track) == CART_OK);
    pass(50u, false);
    assert(state().status == CART_AUDIO_ERROR && named(other[0]));
    assert(play(songs[0], &track) == CART_OK);
    pass(1300u, false);
    assert(state().status == CART_AUDIO_ENDED && named(songs[0]));
    finish();

    for (uint32_t i = 0u; i < 6u; ++i) {
        (void)snprintf(path, sizeof(path), "%s/%s", dir, i < 4u ? other[i] : songs[i - 4u]);
        assert(unlink(path) == 0);
    }
    (void)snprintf(path, sizeof(path), "%s/album/5 folder.wav", dir);
    assert(rmdir(path) == 0);
    (void)snprintf(path, sizeof(path), "%s/album", dir);
    assert(rmdir(path) == 0);
}

/* The place survives the device being switched off. */
static void test_place(void)
{
    uint32_t track = 0u;
    keeping = true;
    boot_virtual();
    assert(state().track == 0u && mod_audio_tick(mod) == UINT32_MAX && saves == 0u);
    assert(play("five.wav", &track) == CART_OK && mod_audio_tick(mod) == UINT32_MAX);
    pass(20u, true);
    assert(mod_audio_tick(mod) == MOD_AUDIO_KEEP_MS && saves == 1u && place.duration_ms == 5000u);
    pass(2000u, true);
    assert(mod_audio_tick(mod) < MOD_AUDIO_KEEP_MS - 1800u && saves == 1u); /* not all the time */
    assert(op(CART_AUDIO_OP_PAUSE, NULL, 0u) == CART_OK);
    const uint32_t at = state().position_ms;
    assert(mod_audio_tick(mod) == UINT32_MAX && saves == 2u && place.position_ms == at && at > 1900u);
    assert(play("none.wav", &track) == CART_OK);
    pass(20u, true);
    assert(state().status == CART_AUDIO_ERROR && mod_audio_tick(mod) == UINT32_MAX && saves == 2u);
    finish();

    boot_virtual();
    cart_audio_state_t s = state();
    assert(s.status == CART_AUDIO_IDLE && s.position_ms == at && s.duration_ms == 5000u && background() == 0u);
    assert(named("five.wav") && mod_audio_tick(mod) == UINT32_MAX && saves == 2u);
    assert(op(CART_AUDIO_OP_RESUME, NULL, 0u) == CART_OK);
    pass(500u, true);
    s = state();
    assert(s.status == CART_AUDIO_PLAYING && s.position_ms >= at + 400u && s.position_ms <= at + 520u);
    expect_tape(0u, at * (RATE / 1000u), RATE / 2u);
    finish(); /* switched off while it plays */
    assert(place.position_ms >= at + 400u);

    boot_virtual();
    assert(op(CART_AUDIO_OP_STOP, NULL, 0u) == CART_OK && op(CART_AUDIO_OP_RESUME, NULL, 0u) == CART_OK);
    pass(5300u, true);
    assert(named("late.wav") && state().skipped == 2u); /* a place is one in a folder */
    assert(play("five.wav", &track) == CART_OK);
    pass(5300u, true);
    assert(state().status == CART_AUDIO_ENDED && mod_audio_tick(mod) == UINT32_MAX && place.position_ms == 0u);
    assert(op(CART_AUDIO_OP_RESUME, NULL, 0u) == CART_OK); /* from the start */
    pass(300u, true);
    assert(state().status == CART_AUDIO_PLAYING && state().position_ms < 400u);
    finish();
    place.uri[0] = 0xffu; /* no text */
    boot_virtual();
    assert(state().track == 0u && op(CART_AUDIO_OP_RESUME, NULL, 0u) == CART_ERR_NOT_FOUND);
    finish();
    keeping = false;
}

int main(void)
{
    static const char *const names[] = {"five.wav", "late.wav", "junk.wav", "float.wav", "empty.wav", "b8.wav",
                                        "b24.wav", "stream.wav", "song.mp3"};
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
    test_volume_of_the_output();
    test_formats_and_errors();
    test_mp3();
    test_broken_mp3();
    test_small_budget();
    test_folder();
    test_place();
    test_full_queue();
    test_switching();

    for (uint32_t i = 0u; i < sizeof(names) / sizeof(names[0]); ++i) {
        (void)snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        assert(unlink(path) == 0);
    }
    assert(rmdir(dir) == 0);
    return 0;
}
