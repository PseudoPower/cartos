#include "app_audio.h"
#include "cart_audio_v1.h"

typedef struct {
    uint16_t probe;
    uint16_t audio;
} state_t;

static bool report(const state_t *s, uint32_t op, const uint8_t *data, size_t len)
{
    return cart_svc_call(s->probe, (uint16_t)op, data, len, NULL, NULL) == CART_OK;
}

static cart_err_t command(const state_t *s, uint32_t key)
{
    uint8_t req[32], resp[4];
    size_t len = sizeof(resp);
    uint16_t op = CART_AUDIO_OP_STOP;
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    switch (key) {
    case AUDIO_KEY_PLAY:
        op = CART_AUDIO_OP_PLAY;
        cart_audio_play_encode(&w, "sd:/歌.mp3", sizeof("sd:/歌.mp3") - 1u);
        break;
    case AUDIO_KEY_PAUSE:   op = CART_AUDIO_OP_PAUSE; break;
    case AUDIO_KEY_RESUME:  op = CART_AUDIO_OP_RESUME; break;
    case AUDIO_KEY_SEEK_500:
        op = CART_AUDIO_OP_SEEK;
        cart_wr_u32(&w, 500u);
        break;
    case AUDIO_KEY_VOLUME_80:
        op = CART_AUDIO_OP_SET_VOLUME;
        cart_audio_volume_encode(&w, 80u);
        break;
    default: break;
    }
    return w.bad ? CART_ERR_OVERFLOW : cart_svc_call(s->audio, op, req, w.len, resp, &len);
}

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev) return CART_APP_WAIT;
    bool ok = true;
    cart_audio_event_kind_t kind;
    cart_audio_state_t st;
    if (ev->type == CART_EV_APP_START) {
        uint8_t resp[CART_AUDIO_STATE_SIZE];
        size_t len = sizeof(resp);
        ok = cart_svc_bind("probe", 1u, &s->probe) == CART_OK &&
             cart_svc_bind(CART_AUDIO_SERVICE, CART_AUDIO_VERSION, &s->audio) == CART_OK &&
             cart_svc_call(s->audio, CART_AUDIO_OP_GET_STATE, NULL, 0u, resp, &len) == CART_OK &&
             report(s, AUDIO_STATE, resp, len);
    } else if (ev->type == CART_EV_KEY) {
        if (ev->arg0 == AUDIO_KEY_EXIT) return CART_APP_EXIT;
        uint8_t out[4];
        cart_wr_t w = cart_wr_init(out, sizeof(out));
        cart_wr_i32(&w, (int32_t)command(s, ev->arg0));
        ok = report(s, AUDIO_RESULT, out, w.len);
    } else if (cart_audio_event_decode(ev, s->audio, &kind, &st)) {
        ok = report(s, (uint32_t)AUDIO_EVENT + (uint32_t)kind, ev->payload, ev->payload_len);
    }
    return ok ? CART_APP_WAIT : CART_APP_FAIL;
}

const cart_native_app_entry_t app_audio = {sizeof(state_t), on_event};
