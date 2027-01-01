#ifndef CARTOS_AUDIO_V1_H
#define CARTOS_AUDIO_V1_H

/* audio v1: one background player shared by all apps. It keeps playing when the
 * app that started it leaves. Every operation is synchronous and immediate.
 *
 *   PLAY        uri_len:u16 reserved:u16 uri          -> track:u32
 *   PAUSE, RESUME, STOP   (empty)
 *   SEEK        position_ms:u32
 *   SET_VOLUME  volume:u8 (0..100) reserved:u8[3]
 *   GET_STATE   (empty)                               -> state            20 B
 *     state: track:u32 position_ms:u32 duration_ms:u32 error:i32
 *            status:u8 volume:u8 skipped:u16
 *   GET_URI     (empty)                               -> as in PLAY
 *     what the last PLAY named, CART_ERR_NOT_FOUND before the first. For an
 *     application that comes back to music it started earlier. Later addition:
 *     a player without it answers CART_ERR_INVALID.
 *   PLAY_FOLDER as PLAY                               -> track:u32
 *     and when it ends, go on with the next of its folder, in the order of the
 *     library service, whichever application is in front. What is damaged on the
 *     way is passed over and counted in skipped. ENDED comes after the last one.
 *   STEP        way:i32 (-1 or 1)
 *     to the one before or after what was named last, also when it has ended.
 *     Every track on the way has a track number of its own. Without one in that
 *     direction nothing happens.
 *     Later additions like GET_URI.
 *
 * A device may remember between two starts what it played and where. Then the
 * state is IDLE with a position, and GET_URI answers.
 *
 * PLAY returning CART_OK means accepted. Whether it opens is told by a state
 * event carrying the same track number. PAUSE, RESUME and SEEK without a loaded
 * track are CART_ERR_NOT_FOUND, but RESUME plays again what was named last once it
 * is IDLE or ENDED: from position_ms, or from the start if it had ended. STOP always succeeds and leaves IDLE. */
#include "cart_abi_wire.h"

#define CART_AUDIO_SERVICE "audio"
#define CART_AUDIO_VERSION 1u

enum {
    CART_AUDIO_OP_PLAY = 1, CART_AUDIO_OP_PAUSE = 2, CART_AUDIO_OP_RESUME = 3,
    CART_AUDIO_OP_STOP = 4, CART_AUDIO_OP_SEEK = 5, CART_AUDIO_OP_SET_VOLUME = 6,
    CART_AUDIO_OP_GET_STATE = 7, CART_AUDIO_OP_GET_URI = 8, CART_AUDIO_OP_PLAY_FOLDER = 9,
    CART_AUDIO_OP_STEP = 10
};

#define CART_AUDIO_TYPES      "mp3 wav" /* for the files service */
#define CART_AUDIO_URI_MAX    512u /* bytes of UTF-8, no NUL on the wire */
#define CART_AUDIO_STATE_SIZE 20u
#define CART_AUDIO_PLAY_MAX   (4u + CART_AUDIO_URI_MAX)

typedef enum {
    CART_AUDIO_IDLE = 0, CART_AUDIO_LOADING = 1, CART_AUDIO_PLAYING = 2,
    CART_AUDIO_PAUSED = 3, CART_AUDIO_ENDED = 4, CART_AUDIO_ERROR = 5
} cart_audio_status_t;

typedef struct {
    uint32_t track;       /* changes with every accepted PLAY, 0 before the first */
    uint32_t position_ms;
    uint32_t duration_ms; /* 0 = unknown */
    int32_t  error;       /* cart_err_t, nonzero only for CART_AUDIO_ERROR */
    uint8_t  status;
    uint8_t  volume;
    uint16_t skipped;     /* damaged files right before this track, PLAY_FOLDER only */
} cart_audio_state_t;

/* CART_EV_SERVICE from the audio service, to whichever app is in front:
 * arg0 = kind, payload = state. Progress keeps only the latest, state changes
 * are all delivered. */
typedef enum { CART_AUDIO_EV_STATE = 1, CART_AUDIO_EV_PROGRESS = 2 } cart_audio_event_kind_t;

static inline void cart_audio_play_encode(cart_wr_t *w, const char *uri, size_t len)
{
    if (len == 0u || len > CART_AUDIO_URI_MAX) {
        w->bad = true;
        return;
    }
    cart_wr_u16(w, (uint16_t)len);
    cart_wr_u16(w, 0u);
    cart_wr_bytes(w, uri, len);
}

/* *out_uri points into buf and is not terminated. */
static inline bool cart_audio_play_decode(const uint8_t *buf, size_t len, const uint8_t **out_uri,
                                          uint16_t *out_len)
{
    cart_rd_t r = cart_rd_init(buf, len);
    *out_len = cart_rd_u16(&r);
    cart_rd_zero(&r, 2u);
    *out_uri = cart_rd_take(&r, *out_len);
    return cart_rd_done(&r) && *out_len != 0u && *out_len <= CART_AUDIO_URI_MAX &&
           cart_utf8_valid(*out_uri, *out_len);
}

static inline void cart_audio_volume_encode(cart_wr_t *w, uint8_t volume)
{
    cart_wr_u8(w, volume);
    cart_wr_zero(w, 3u);
}

static inline bool cart_audio_volume_decode(const uint8_t *buf, size_t len, uint8_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    *out = cart_rd_u8(&r);
    cart_rd_zero(&r, 3u);
    return cart_rd_done(&r) && *out <= 100u;
}

static inline bool cart_audio_step_decode(const uint8_t *buf, size_t len, int32_t *way)
{
    cart_rd_t r = cart_rd_init(buf, len);
    *way = cart_rd_i32(&r);
    return cart_rd_done(&r) && (*way == 1 || *way == -1);
}

static inline void cart_audio_state_encode(cart_wr_t *w, const cart_audio_state_t *s)
{
    cart_wr_u32(w, s->track);
    cart_wr_u32(w, s->position_ms);
    cart_wr_u32(w, s->duration_ms);
    cart_wr_i32(w, s->error);
    cart_wr_u8(w, s->status);
    cart_wr_u8(w, s->volume);
    cart_wr_u16(w, s->skipped);
}

static inline bool cart_audio_state_decode(const uint8_t *buf, size_t len, cart_audio_state_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->track = cart_rd_u32(&r);
    out->position_ms = cart_rd_u32(&r);
    out->duration_ms = cart_rd_u32(&r);
    out->error = cart_rd_i32(&r);
    out->status = cart_rd_u8(&r);
    out->volume = cart_rd_u8(&r);
    out->skipped = cart_rd_u16(&r);
    return cart_rd_done(&r) && out->status <= CART_AUDIO_ERROR && out->volume <= 100u &&
           (out->status == CART_AUDIO_ERROR ? out->error < 0 : out->error == 0);
}

static inline cart_event_t cart_audio_event_encode(cart_audio_event_kind_t kind,
                                                   const cart_audio_state_t *s, uint16_t svc_id)
{
    cart_event_t ev = {
        .type = CART_EV_SERVICE, .source_svc_id = svc_id, .target_app_gen = CART_APP_GEN_SYSTEM,
        .coalesce_key = kind == CART_AUDIO_EV_PROGRESS ? 1u : 0u, .arg0 = (uint32_t)kind
    };
    cart_wr_t w = cart_wr_init(ev.payload, sizeof(ev.payload));
    cart_audio_state_encode(&w, s);
    ev.payload_len = (uint16_t)w.len;
    return ev;
}

/* False for events of any other service: apps see audio they did not start. */
static inline bool cart_audio_event_decode(const cart_event_t *ev, uint16_t svc_id,
                                           cart_audio_event_kind_t *out_kind, cart_audio_state_t *out)
{
    if (ev->type != CART_EV_SERVICE || ev->source_svc_id != svc_id ||
        (ev->arg0 != CART_AUDIO_EV_STATE && ev->arg0 != CART_AUDIO_EV_PROGRESS) ||
        ev->payload_len > CART_EVENT_INLINE_MAX) {
        return false;
    }
    *out_kind = (cart_audio_event_kind_t)ev->arg0;
    return cart_audio_state_decode(ev->payload, ev->payload_len, out);
}

#endif /* CARTOS_AUDIO_V1_H */
