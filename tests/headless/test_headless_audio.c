/* audio v1 through a real app: playback outlives it, progress coalesces. */
#include "apps/app_audio.h"
#include "stub_audio.h"

static const cart_manifest_t m_audio = {.id = "music", .abi_ver = 1u, .arch = CART_ARCH_NATIVE,
    .ram_bytes = 1024u, .req_count = 2u, .requires_svc = {{"probe", 1u}, {"audio", 1u}}};
static const cart_static_app_t apps[] = {{"music", "音乐", &m_audio, &app_audio, true, NULL, NULL}};
static const cart_registry_t reg = {apps, 1u};

static hl_env_t     env;
static hl_probe_t   probe;
static stub_audio_t audio;

static cart_audio_state_t reported(uint32_t op, uint32_t nth)
{
    const hl_report_t *e = hl_probe_find(&probe, (uint16_t)op, nth);
    cart_audio_state_t s;
    assert(e && cart_audio_state_decode(e->data, e->len, &s));
    return s;
}

static uint32_t events(cart_audio_event_kind_t kind)
{
    return hl_probe_count(&probe, (uint16_t)((uint32_t)AUDIO_EVENT + (uint32_t)kind));
}

static cart_err_t press(uint32_t key)
{
    probe.count = 0u;
    hl_post(&env, CART_EV_KEY, key, 0);
    (void)hl_settle(&env);
    const hl_report_t *e = hl_probe_find(&probe, AUDIO_RESULT, 0u);
    assert(e);
    cart_rd_t r = cart_rd_init(e->data, e->len);
    return (cart_err_t)cart_rd_i32(&r);
}

int main(void)
{
    hl_init(&env, &reg, "music", "music");
    hl_create(&env);
    hl_probe_init(&probe);
    hl_register(&env, &probe.svc, NULL);
    stub_audio_init(&audio);
    hl_register(&env, &audio.svc, NULL);
    hl_start(&env, "music");
    assert(reported(AUDIO_STATE, 0u).status == CART_AUDIO_IDLE && reported(AUDIO_STATE, 0u).track == 0u);

    assert(press(AUDIO_KEY_PAUSE) == CART_ERR_NOT_FOUND);
    assert(press(AUDIO_KEY_SEEK_500) == CART_ERR_NOT_FOUND);
    assert(press(AUDIO_KEY_STOP) == CART_OK && events(CART_AUDIO_EV_STATE) == 0u);

    /* Accepted is not playing: the outcome comes as events. */
    assert(press(AUDIO_KEY_PLAY) == CART_OK && strcmp(audio.uri, "sd:/歌.mp3") == 0);
    assert(reported(AUDIO_EVENT + 1u, 0u).status == CART_AUDIO_LOADING);
    probe.count = 0u;
    stub_audio_opened(&audio, &env, CART_ERR_IO, 0u);
    (void)hl_settle(&env);
    assert(reported(AUDIO_EVENT + 1u, 0u).status == CART_AUDIO_ERROR);
    assert(reported(AUDIO_EVENT + 1u, 0u).error == CART_ERR_IO && reported(AUDIO_EVENT + 1u, 0u).track == 1u);

    assert(press(AUDIO_KEY_PLAY) == CART_OK);
    probe.count = 0u;
    stub_audio_opened(&audio, &env, CART_OK, 10000u);
    for (uint32_t i = 0u; i < 5u; ++i) stub_audio_advance(&audio, &env, 1000u);
    (void)hl_settle(&env);
    assert(events(CART_AUDIO_EV_STATE) == 1u && events(CART_AUDIO_EV_PROGRESS) == 1u);
    assert(reported(AUDIO_EVENT + 2u, 0u).position_ms == 5000u);

    assert(press(AUDIO_KEY_VOLUME_80) == CART_OK && press(AUDIO_KEY_SEEK_500) == CART_OK);
    assert(press(AUDIO_KEY_PAUSE) == CART_OK && press(AUDIO_KEY_RESUME) == CART_OK);

    /* The app goes away, the music does not. */
    const uint32_t gen = cart_host_app_gen(env.host);
    probe.count = 0u;
    hl_post(&env, CART_EV_KEY, AUDIO_KEY_EXIT, 0);
    (void)hl_settle(&env);
    assert(cart_host_app_gen(env.host) != gen);
    const cart_audio_state_t s = reported(AUDIO_STATE, 0u);
    assert(s.status == CART_AUDIO_PLAYING && s.track == 2u && s.position_ms == 500u && s.volume == 80u);
    stub_audio_advance(&audio, &env, 20000u);
    (void)hl_settle(&env);
    assert(reported(AUDIO_EVENT + 1u, 0u).status == CART_AUDIO_ENDED);
    assert(reported(AUDIO_EVENT + 1u, 0u).position_ms == 10000u);

    /* Same event type from another source is not audio. */
    probe.count = 0u;
    hl_post(&env, CART_EV_SERVICE, CART_AUDIO_EV_STATE, 0);
    (void)hl_settle(&env);
    assert(probe.count == 0u);
    hl_finish(&env);
    return 0;
}
