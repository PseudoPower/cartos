/* One track: play, pause, ten seconds back and forth, volume. The player runs
 * on without this application, which picks it up again at the next start. The
 * path comes with the start, "music.wav" if none does. */
#include "cart_audio_v1.h"
#include "cart_text.h"
#include "cart_ui.h"

#define STEP_MS     10000u
#define STEP_VOLUME 10u

typedef struct {
    uint16_t           audio;
    uint32_t           status;
    uint32_t           time;
    uint32_t           play, stop, back, forth, softer, louder;
    uint32_t           volume;
    cart_audio_state_t now;
    cart_ui_t          ui;
    char               path[CART_LAUNCH_ARGS_MAX + 1u];
    char               line[96];
    uint8_t            batch[1024];
} state_t;

static cart_err_t command(const state_t *s, uint16_t op, const cart_wr_t *w)
{
    return cart_svc_call(s->audio, op, w ? w->buf : NULL, w ? w->len : 0u, NULL, NULL);
}

static cart_err_t refresh(state_t *s)
{
    uint8_t resp[CART_AUDIO_STATE_SIZE];
    size_t len = sizeof(resp);
    const cart_err_t err = cart_svc_call(s->audio, CART_AUDIO_OP_GET_STATE, NULL, 0u, resp, &len);
    if (err != CART_OK) return err;
    return cart_audio_state_decode(resp, len, &s->now) ? CART_OK : CART_ERR_FAULT;
}

static const char *status_text(const cart_audio_state_t *a)
{
    switch (a->status) {
    case CART_AUDIO_LOADING: return "正在打开";
    case CART_AUDIO_PLAYING: return "正在播放";
    case CART_AUDIO_PAUSED:  return "已暂停";
    case CART_AUDIO_ENDED:   return "播放结束";
    case CART_AUDIO_ERROR:
        switch (a->error) {
        case CART_ERR_NOT_FOUND: return "找不到文件";
        case CART_ERR_DENIED:    return "不允许打开这个位置";
        case CART_ERR_FAULT:     return "文件已损坏，或者不是音乐";
        case CART_ERR_VERSION:   return "不支持这种格式";
        default:                 return "播放失败";
        }
    default:                 return "未播放";
    }
}

static cart_err_t show(state_t *s)
{
    const cart_audio_state_t *a = &s->now;
    const bool loaded = a->status == CART_AUDIO_PLAYING || a->status == CART_AUDIO_PAUSED;
    cart_ui_t *ui = &s->ui;
    cart_ui_text(ui, s->status, CART_UI_PROP_TEXT, status_text(a));
    cart_text_t t = cart_text(s->line, sizeof(s->line));
    cart_text_time(&t, a->position_ms);
    cart_text_add(&t, " / ");
    cart_text_time(&t, a->duration_ms);
    cart_ui_text(ui, s->time, CART_UI_PROP_TEXT, s->line);
    t = cart_text(s->line, sizeof(s->line));
    cart_text_add(&t, "音量 ");
    cart_text_u32(&t, a->volume);
    cart_ui_text(ui, s->volume, CART_UI_PROP_TEXT, s->line);
    cart_ui_text(ui, s->play, CART_UI_PROP_TEXT, a->status == CART_AUDIO_PLAYING ? "暂停" : "播放");
    cart_ui_set(ui, s->play, CART_UI_PROP_ENABLED, a->status == CART_AUDIO_LOADING ? 0u : 1u);
    cart_ui_set(ui, s->stop, CART_UI_PROP_ENABLED, loaded ? 1u : 0u);
    cart_ui_set(ui, s->back, CART_UI_PROP_ENABLED, loaded ? 1u : 0u);
    cart_ui_set(ui, s->forth, CART_UI_PROP_ENABLED, loaded ? 1u : 0u);
    return cart_ui_commit(ui, CART_REFRESH_FAST);
}

static uint32_t button(cart_ui_t *ui, uint32_t parent, const char *text)
{
    const uint32_t id = cart_ui_add(ui, CART_UI_ROW_BTN, parent);
    cart_ui_text(ui, id, CART_UI_PROP_TEXT, text);
    cart_ui_set(ui, id, CART_UI_PROP_WEIGHT, 1u);
    return id;
}

static uint32_t centred(cart_ui_t *ui, uint32_t parent, uint32_t style)
{
    const uint32_t id = cart_ui_add(ui, CART_UI_TEXT, parent);
    cart_ui_set(ui, id, CART_UI_PROP_ALIGN, 1u);
    cart_ui_set(ui, id, CART_UI_PROP_STYLE, style);
    return id;
}

static cart_err_t start(state_t *s, const cart_event_t *ev)
{
    cart_text_t t = cart_text(s->path, sizeof(s->path));
    if (ev->payload_len == 0u) cart_text_add(&t, "music.wav");
    else memcpy(s->path, ev->payload, ev->payload_len); /* one byte longer and zeroed */
    uint16_t ui_svc = 0u;
    cart_err_t err = cart_svc_bind(CART_UI_SERVICE, CART_UI_VERSION, &ui_svc);
    if (err == CART_OK) err = cart_svc_bind(CART_AUDIO_SERVICE, CART_AUDIO_VERSION, &s->audio);
    if (err == CART_OK) err = refresh(s);
    if (err != CART_OK) return err;

    cart_ui_t *ui = &s->ui;
    cart_ui_init(ui, ui_svc, s->batch, sizeof(s->batch));
    const uint32_t screen = cart_ui_add(ui, CART_UI_SCREEN, 0u);
    cart_ui_text(ui, cart_ui_add(ui, CART_UI_TOP_BAR, screen), CART_UI_PROP_TEXT, "音乐");
    const uint32_t body = cart_ui_add(ui, CART_UI_COLUMN, screen);
    cart_ui_set(ui, body, CART_UI_PROP_WEIGHT, 1u);
    cart_ui_set(ui, body, CART_UI_PROP_PADDING, 24u);
    cart_ui_set(ui, body, CART_UI_PROP_GAP, 24u);
    s->status = centred(ui, body, 1u);
    s->time = centred(ui, body, 0u);
    err = cart_ui_commit(ui, CART_REFRESH_FULL);
    if (err != CART_OK) return err;
    uint32_t row = cart_ui_add(ui, CART_UI_ROW, body);
    s->play = button(ui, row, "播放");
    s->stop = button(ui, row, "停止");
    row = cart_ui_add(ui, CART_UI_ROW, body);
    s->back = button(ui, row, "后退 10 秒");
    s->forth = button(ui, row, "前进 10 秒");
    s->volume = centred(ui, body, 0u);
    row = cart_ui_add(ui, CART_UI_ROW, body);
    s->softer = button(ui, row, "减小音量");
    s->louder = button(ui, row, "增大音量");
    err = cart_ui_commit(ui, CART_REFRESH_FULL);
    return err == CART_OK ? show(s) : err;
}

static cart_err_t toggle(const state_t *s, cart_wr_t *w)
{
    if (s->now.status == CART_AUDIO_PLAYING) return command(s, CART_AUDIO_OP_PAUSE, NULL);
    if (s->now.status == CART_AUDIO_PAUSED) return command(s, CART_AUDIO_OP_RESUME, NULL);
    cart_audio_play_encode(w, s->path, strlen(s->path));
    uint8_t track[4];
    size_t len = sizeof(track);
    return cart_svc_call(s->audio, CART_AUDIO_OP_PLAY, w->buf, w->len, track, &len);
}

/* False if the button is not ours. */
static bool pressed(state_t *s, uint32_t node, cart_err_t *err)
{
    uint8_t req[8u + CART_LAUNCH_ARGS_MAX];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_audio_state_t *a = &s->now;
    if (node == s->play) {
        *err = toggle(s, &w);
    } else if (node == s->stop) {
        *err = command(s, CART_AUDIO_OP_STOP, NULL);
    } else if (node == s->back || node == s->forth) {
        const uint32_t left = a->duration_ms - a->position_ms;
        const uint32_t to = node == s->back ? (a->position_ms > STEP_MS ? a->position_ms - STEP_MS : 0u)
                                            : a->position_ms + (left < STEP_MS ? left : STEP_MS);
        cart_wr_u32(&w, to);
        *err = command(s, CART_AUDIO_OP_SEEK, &w);
    } else if (node == s->softer || node == s->louder) {
        const uint32_t v = a->volume;
        const uint32_t to = node == s->softer ? (v > STEP_VOLUME ? v - STEP_VOLUME : 0u)
                                              : (v + STEP_VOLUME < 100u ? v + STEP_VOLUME : 100u);
        cart_audio_volume_encode(&w, (uint8_t)to);
        *err = command(s, CART_AUDIO_OP_SET_VOLUME, &w);
    } else {
        return false;
    }
    return true;
}

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev) return CART_APP_WAIT;
    if (ev->type == CART_EV_APP_START) return start(s, ev) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
    if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_BACK) return CART_APP_EXIT;

    cart_ui_event_t e;
    cart_audio_event_kind_t kind;
    cart_audio_state_t told;
    cart_err_t err = CART_OK;
    if (cart_audio_event_decode(ev, s->audio, &kind, &told)) {
        /* What is true now, which may already be newer than the event. */
    } else if (!cart_ui_event_decode(ev, s->ui.svc_id, &e) || e.kind != CART_UI_EV_CLICK ||
               refresh(s) != CART_OK || !pressed(s, e.node_id, &err)) {
        return CART_APP_WAIT;
    }
    if (refresh(s) != CART_OK) return CART_APP_FAIL;
    if (err == CART_ERR_QUOTA || err == CART_ERR_NOMEM) { /* PLAY was refused */
        s->now.status = CART_AUDIO_ERROR;
        s->now.error = (int32_t)err;
    }
    return show(s) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
}

const cart_app_entry_t app_music = {sizeof(state_t), on_event};
