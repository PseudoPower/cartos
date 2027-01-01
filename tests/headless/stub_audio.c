#include "stub_audio.h"

static void post(const stub_audio_t *a, cart_host_t *host, cart_audio_event_kind_t kind)
{
    const cart_event_t ev = cart_audio_event_encode(kind, &a->state, a->svc_id);
    assert(cart_post_event(host, &ev) == CART_OK);
}

static void enter(stub_audio_t *a, cart_host_t *host, cart_audio_status_t status)
{
    if (a->state.status == status) return;
    a->state.status = (uint8_t)status;
    post(a, host, CART_AUDIO_EV_STATE);
}

static bool loaded(const stub_audio_t *a)
{
    return a->state.status == CART_AUDIO_PLAYING || a->state.status == CART_AUDIO_PAUSED;
}

static cart_err_t audio_call(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                             const uint8_t *req, size_t req_len, uint8_t *resp, size_t *resp_io_len)
{
    stub_audio_t *a = (stub_audio_t *)ctx;
    a->svc_id = account.svc_id;
    cart_wr_t w = cart_wr_init(resp, resp && resp_io_len ? *resp_io_len : 0u);
    cart_rd_t r = cart_rd_init(req, req_len);
    cart_err_t err = CART_OK;

    switch (op) {
    case CART_AUDIO_OP_PLAY: {
        const uint8_t *uri;
        uint16_t len;
        if (!cart_audio_play_decode(req, req_len, &uri, &len)) return CART_ERR_INVALID;
        cart_wr_u32(&w, a->state.track + 1u);
        if (w.bad) return CART_ERR_OVERFLOW;
        memcpy(a->uri, uri, len);
        a->uri[len] = '\0';
        a->state = (cart_audio_state_t){
            .track = a->state.track + 1u, .volume = a->state.volume, .status = CART_AUDIO_LOADING
        };
        post(a, host, CART_AUDIO_EV_STATE);
        break;
    }
    case CART_AUDIO_OP_PAUSE:
    case CART_AUDIO_OP_RESUME:
        if (req_len != 0u) return CART_ERR_INVALID;
        if (!loaded(a)) return CART_ERR_NOT_FOUND;
        enter(a, host, op == CART_AUDIO_OP_PAUSE ? CART_AUDIO_PAUSED : CART_AUDIO_PLAYING);
        break;
    case CART_AUDIO_OP_STOP:
        if (req_len != 0u) return CART_ERR_INVALID;
        a->state.position_ms = 0u;
        a->state.duration_ms = 0u;
        a->state.error = 0;
        enter(a, host, CART_AUDIO_IDLE);
        break;
    case CART_AUDIO_OP_SEEK: {
        const uint32_t to = cart_rd_u32(&r);
        if (!cart_rd_done(&r)) return CART_ERR_INVALID;
        if (!loaded(a)) return CART_ERR_NOT_FOUND;
        a->state.position_ms = to < a->state.duration_ms ? to : a->state.duration_ms;
        break;
    }
    case CART_AUDIO_OP_SET_VOLUME: {
        uint8_t volume;
        if (!cart_audio_volume_decode(req, req_len, &volume)) return CART_ERR_INVALID;
        a->state.volume = volume;
        break;
    }
    case CART_AUDIO_OP_GET_STATE:
        if (req_len != 0u) return CART_ERR_INVALID;
        cart_audio_state_encode(&w, &a->state);
        if (w.bad) err = CART_ERR_OVERFLOW;
        break;
    default:
        return CART_ERR_INVALID;
    }
    if (err == CART_OK && resp_io_len) *resp_io_len = w.len;
    return err;
}

void stub_audio_init(stub_audio_t *a)
{
    memset(a, 0, sizeof(*a));
    a->state.volume = 50u;
    a->svc = (cart_service_t){
        .name = CART_AUDIO_SERVICE, .version = CART_AUDIO_VERSION, .ctx = a, .call_sync = audio_call
    };
}

void stub_audio_opened(stub_audio_t *a, hl_env_t *env, cart_err_t err, uint32_t duration_ms)
{
    assert(a->state.status == CART_AUDIO_LOADING);
    a->state.error = (int32_t)err;
    a->state.duration_ms = err == CART_OK ? duration_ms : 0u;
    enter(a, env->host, err == CART_OK ? CART_AUDIO_PLAYING : CART_AUDIO_ERROR);
}

void stub_audio_advance(stub_audio_t *a, hl_env_t *env, uint32_t ms)
{
    if (a->state.status != CART_AUDIO_PLAYING) return;
    const uint32_t left = a->state.duration_ms - a->state.position_ms;
    a->state.position_ms += ms < left ? ms : left;
    if (ms < left) {
        post(a, env->host, CART_AUDIO_EV_PROGRESS);
    } else {
        enter(a, env->host, CART_AUDIO_ENDED);
    }
}
