#include "mod_audio.h"

#include "cart_audio_v1.h"
#include "wav.h"

#include <string.h>

#define QUEUE_MS    300u /* kept in the output */
#define CHECK_US    50000u
#define RETRY_US    20000u
#define PROGRESS_US 1000000u
#define FRAMES      2048u
#define NEWS        8u

typedef struct {
    uint8_t in[FRAMES * 6u];
    int16_t out[FRAMES * 2u];
} buffers_t;

struct mod_audio {
    cart_sys_hal_t  sys;
    cart_file_api_t files;
    cart_pcm_api_t  pcm;
    cart_notify_t   notify;

    /* Under sys's lock. Posting events takes the host's lock inside ours; the
     * host never calls a service with its own held. */
    cart_host_t       *host;
    uint16_t           svc_id;
    cart_audio_state_t state;
    bool               seeking; /* the worker has yet to follow state.position_ms */
    buffers_t         *buf;     /* set by PLAY, taken back by the worker when nothing plays */
    cart_mem_ticket_t  ticket;
    cart_audio_state_t news[NEWS]; /* state events the worker still has to post */
    uint32_t           news_count;
    uint16_t           uri_len;
    uint8_t            uri[CART_AUDIO_URI_MAX];

    /* Worker only. */
    uint32_t loaded; /* track whose file and output are open, 0 = none */
    void    *file;
    wav_t    wav;
    uint32_t next;   /* frame to read */
    bool     paused;
    uint64_t progress_at;
    uint8_t  open_uri[CART_AUDIO_URI_MAX];
};

static void lock(mod_audio_t *m) { m->sys.lock_fn(m->sys.ctx); }
static void unlock(mod_audio_t *m) { m->sys.unlock_fn(m->sys.ctx); }
static uint64_t now(const mod_audio_t *m) { return m->sys.now_us(m->sys.ctx); }

static bool is_loaded(const cart_audio_state_t *s)
{
    return s->status == CART_AUDIO_PLAYING || s->status == CART_AUDIO_PAUSED;
}

/* Locked. Every change is told in order. Only when the application has not
 * looked for a long time do the oldest give way to the newest. */
static void enter(mod_audio_t *m, cart_audio_status_t status)
{
    m->state.status = (uint8_t)status;
    if (m->news_count == NEWS) {
        memmove(&m->news[0], &m->news[1], (NEWS - 1u) * sizeof(m->news[0]));
        --m->news_count;
    }
    m->news[m->news_count++] = m->state;
}

/* ---- Worker ---- */

/* False when the queue of the host is full and some news is left. */
static bool tell(mod_audio_t *m)
{
    bool all = true;
    lock(m);
    while (m->news_count != 0u && all) {
        const cart_event_t ev = cart_audio_event_encode(CART_AUDIO_EV_STATE, &m->news[0], m->svc_id);
        all = cart_post_event(m->host, &ev) != CART_ERR_OVERFLOW;
        if (!all) break;
        --m->news_count;
        memmove(&m->news[0], &m->news[1], m->news_count * sizeof(m->news[0]));
    }
    unlock(m);
    return all;
}

static void close_track(mod_audio_t *m)
{
    if (m->loaded == 0u) return;
    m->pcm.close(m->pcm.ctx);
    m->files.close(m->files.ctx, m->file);
    m->file = NULL;
    m->loaded = 0u;
}

static void open_track(mod_audio_t *m, uint32_t track, size_t uri_len)
{
    uint64_t size = 0u;
    cart_err_t err = m->files.open(m->files.ctx, (const char *)m->open_uri, uri_len, &m->file, &size);
    if (err == CART_OK) {
        err = wav_open(&m->files, m->file, size, &m->wav);
        if (err == CART_OK) err = m->pcm.open(m->pcm.ctx, m->wav.rate, m->wav.channels);
        if (err != CART_OK) m->files.close(m->files.ctx, m->file);
    }
    if (err == CART_OK) {
        m->loaded = track;
        m->next = 0u;
        m->paused = false;
        m->progress_at = now(m) + PROGRESS_US;
    }
    lock(m);
    if (m->state.track == track && m->state.status == CART_AUDIO_LOADING) { /* still wanted */
        m->state.error = (int32_t)err;
        if (err == CART_OK) {
            m->state.duration_ms = (uint32_t)((uint64_t)m->wav.frames * 1000u / m->wav.rate);
        }
        enter(m, err == CART_OK ? CART_AUDIO_PLAYING : CART_AUDIO_ERROR);
    }
    unlock(m);
}

/* Reads ahead until enough is queued. */
static cart_err_t fill(mod_audio_t *m, buffers_t *buf, int32_t volume)
{
    const size_t enough = (size_t)m->wav.rate * QUEUE_MS / 1000u;
    size_t queued = m->pcm.queued(m->pcm.ctx);
    while (queued < enough && m->next < m->wav.frames) {
        size_t n = m->wav.frames - m->next;
        if (n > FRAMES) n = FRAMES;
        cart_err_t err = m->files.read_at(m->files.ctx, m->file,
                                          m->wav.data + (uint64_t)m->next * m->wav.frame_bytes, buf->in,
                                          n * m->wav.frame_bytes);
        if (err != CART_OK) return err;
        wav_convert(&m->wav, buf->in, buf->out, n, volume);
        err = m->pcm.write(m->pcm.ctx, buf->out, n);
        if (err == CART_ERR_BUSY) return CART_OK;
        if (err != CART_OK) return err;
        m->next += (uint32_t)n;
        queued += n;
    }
    return CART_OK;
}

static void settle(mod_audio_t *m)
{
    void *buf = NULL;
    lock(m);
    if (m->state.status != CART_AUDIO_LOADING && !is_loaded(&m->state)) {
        buf = m->buf;
        m->buf = NULL;
    }
    /* PLAY can install the next buffer and host as soon as we unlock.
     * Keep the owner of this ticket together with the detached buffer. */
    cart_host_t *host = m->host;
    const cart_mem_ticket_t ticket = m->ticket;
    unlock(m);
    if (!buf) return;
    m->sys.free_fn(m->sys.ctx, buf);
    (void)cart_mem_release(cart_host_memory(host), ticket);
}

/* One look at the track that should be playing. */
static uint32_t play(mod_audio_t *m)
{
    lock(m);
    const cart_audio_state_t want = m->state;
    const bool seeking = m->seeking;
    m->seeking = false;
    buffers_t *buf = m->buf; /* ours while the track is loaded: only this thread frees it */
    const size_t uri_len = m->uri_len;
    if (want.status == CART_AUDIO_LOADING) memcpy(m->open_uri, m->uri, uri_len);
    unlock(m);

    if (want.status == CART_AUDIO_LOADING || !is_loaded(&want) || m->loaded != want.track) close_track(m);
    if (want.status == CART_AUDIO_LOADING) {
        open_track(m, want.track, uri_len);
        return CART_WORK_NOW;
    }
    if (m->loaded == 0u) return CART_WORK_IDLE;

    if (seeking) {
        m->pcm.clear(m->pcm.ctx);
        const uint64_t frame = (uint64_t)want.position_ms * m->wav.rate / 1000u;
        m->next = frame < m->wav.frames ? (uint32_t)frame : m->wav.frames;
    }
    const bool pause = want.status == CART_AUDIO_PAUSED;
    if (pause != m->paused) {
        m->pcm.pause(m->pcm.ctx, pause);
        m->paused = pause;
    }
    if (pause) return CART_WORK_IDLE;

    const int32_t volume = (int32_t)want.volume * want.volume * 256 / 10000; /* closer to the ear */
    const cart_err_t err = fill(m, buf, volume);
    const size_t queued = m->pcm.queued(m->pcm.ctx);
    const bool ended = m->next >= m->wav.frames && queued == 0u;
    const uint32_t position =
        (uint32_t)((uint64_t)(m->next - (queued < m->next ? queued : m->next)) * 1000u / m->wav.rate);
    uint32_t wait = CHECK_US;
    lock(m);
    if (m->state.track == want.track && is_loaded(&m->state) && !m->seeking) {
        if (err != CART_OK) {
            m->state.error = (int32_t)err;
            enter(m, CART_AUDIO_ERROR);
            wait = CART_WORK_NOW;
        } else if (ended) {
            m->state.position_ms = m->state.duration_ms;
            enter(m, CART_AUDIO_ENDED);
            wait = CART_WORK_NOW;
        } else {
            m->state.position_ms = position;
            if (now(m) >= m->progress_at) {
                m->progress_at = now(m) + PROGRESS_US;
                const cart_event_t ev = cart_audio_event_encode(CART_AUDIO_EV_PROGRESS, &m->state, m->svc_id);
                (void)cart_post_event(m->host, &ev); /* the next one makes up for it */
            }
        }
    }
    unlock(m);
    if (wait != CART_WORK_NOW) {
        const uint64_t left_us = (uint64_t)queued * 1000000u / m->wav.rate;
        if (left_us < wait) wait = left_us > 2000u ? (uint32_t)left_us : 2000u; /* the last bit */
    }
    return wait;
}

uint32_t mod_audio_work(void *ctx)
{
    mod_audio_t *m = (mod_audio_t *)ctx;
    lock(m);
    const bool ready = m->host != NULL;
    unlock(m);
    if (!ready) return CART_WORK_IDLE;
    const bool told = tell(m); /* LOADING before PLAYING */
    const uint32_t wait = play(m);
    settle(m);
    return !told && wait > RETRY_US ? RETRY_US : wait;
}

/* ---- Service ---- */

static cart_err_t start_track(mod_audio_t *m, cart_host_t *host, uint16_t svc_id, const uint8_t *uri,
                              uint16_t len, uint32_t *out_track)
{
    buffers_t *buf = NULL;
    cart_mem_ticket_t ticket = 0u;
    for (;;) {
        lock(m);
        if (m->buf || buf) {
            if (!m->buf) {
                m->buf = buf;
                m->ticket = ticket;
            }
            m->host = host;
            m->svc_id = svc_id;
            memcpy(m->uri, uri, len);
            m->uri_len = len;
            uint32_t track = m->state.track + 1u;
            if (track == 0u) track = 1u;
            m->state = (cart_audio_state_t){.track = track, .volume = m->state.volume};
            m->seeking = false;
            enter(m, CART_AUDIO_LOADING);
            *out_track = track;
            unlock(m);
            return CART_OK;
        }
        unlock(m);
        /* Only this thread adds buffers, so these will be used. */
        cart_mem_ledger_t *mem = cart_host_memory(host);
        const cart_mem_account_t account = {.svc_id = svc_id, .pool = CART_MEM_BACKGROUND};
        cart_err_t err = cart_mem_reserve(mem, account, MOD_AUDIO_BYTES, &ticket);
        if (err != CART_OK) return err;
        buf = (buffers_t *)m->sys.alloc_fn(m->sys.ctx, sizeof(*buf));
        err = buf ? cart_mem_commit(mem, ticket, MOD_AUDIO_BYTES) : CART_ERR_NOMEM;
        if (err != CART_OK) {
            m->sys.free_fn(m->sys.ctx, buf);
            (void)cart_mem_release(mem, ticket);
            return err;
        }
    }
}

static cart_err_t call_sync(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                            const uint8_t *req, size_t len, uint8_t *resp, size_t *resp_len)
{
    mod_audio_t *m = (mod_audio_t *)ctx;
    cart_wr_t w = cart_wr_init(resp, resp && resp_len ? *resp_len : 0u);
    cart_err_t err = CART_OK;
    if (op == CART_AUDIO_OP_PLAY) {
        const uint8_t *uri = NULL;
        uint16_t uri_len = 0u;
        uint32_t track = 0u;
        if (!cart_audio_play_decode(req, len, &uri, &uri_len)) return CART_ERR_INVALID;
        if (w.cap < 4u) return CART_ERR_OVERFLOW; /* before anything starts */
        err = start_track(m, host, account.svc_id, uri, uri_len, &track);
        if (err != CART_OK) return err;
        cart_wr_u32(&w, track);
        *resp_len = w.len;
        cart_notify(&m->notify);
        return CART_OK;
    }

    cart_rd_t r = cart_rd_init(req, len);
    uint32_t to = 0u;
    uint8_t volume = 0u;
    if (op == CART_AUDIO_OP_SEEK) to = cart_rd_u32(&r);
    if (op == CART_AUDIO_OP_SET_VOLUME ? !cart_audio_volume_decode(req, len, &volume) : !cart_rd_done(&r)) {
        return CART_ERR_INVALID;
    }
    lock(m);
    cart_audio_state_t *s = &m->state;
    switch (op) {
    case CART_AUDIO_OP_PAUSE:
    case CART_AUDIO_OP_RESUME: {
        const cart_audio_status_t next = op == CART_AUDIO_OP_PAUSE ? CART_AUDIO_PAUSED : CART_AUDIO_PLAYING;
        if (!is_loaded(s)) err = CART_ERR_NOT_FOUND;
        else if (s->status != next) enter(m, next);
        break;
    }
    case CART_AUDIO_OP_STOP:
        s->position_ms = s->duration_ms = 0u;
        s->error = 0;
        if (s->status != CART_AUDIO_IDLE) enter(m, CART_AUDIO_IDLE);
        break;
    case CART_AUDIO_OP_SEEK:
        if (is_loaded(s)) {
            s->position_ms = to < s->duration_ms ? to : s->duration_ms;
            m->seeking = true;
        } else {
            err = CART_ERR_NOT_FOUND;
        }
        break;
    case CART_AUDIO_OP_SET_VOLUME:
        s->volume = volume;
        break;
    case CART_AUDIO_OP_GET_STATE:
        cart_audio_state_encode(&w, s);
        break;
    default:
        err = CART_ERR_INVALID;
        break;
    }
    unlock(m);
    if (err != CART_OK) return err;
    if (w.bad) return CART_ERR_OVERFLOW;
    if (resp_len) *resp_len = w.len;
    if (op != CART_AUDIO_OP_GET_STATE) cart_notify(&m->notify);
    return CART_OK;
}

cart_service_t mod_audio_service(mod_audio_t *m)
{
    return (cart_service_t){
        .name = CART_AUDIO_SERVICE, .version = CART_AUDIO_VERSION, .ctx = m,
        .memory = {.allow_background = true}, .call_sync = call_sync
    };
}

cart_err_t mod_audio_create(const mod_audio_cfg_t *cfg, mod_audio_t **out)
{
    if (!cfg || !cfg->sys || !cfg->files.open || !cfg->pcm.open || !out || cfg->volume > 100u) {
        return CART_ERR_INVALID;
    }
    mod_audio_t *m = (mod_audio_t *)cfg->sys->alloc_fn(cfg->sys->ctx, sizeof(*m));
    if (!m) return CART_ERR_NOMEM;
    memset(m, 0, sizeof(*m));
    m->sys = *cfg->sys;
    m->files = cfg->files;
    m->pcm = cfg->pcm;
    m->notify = cfg->notify;
    m->state.volume = cfg->volume;
    *out = m;
    return CART_OK;
}

void mod_audio_destroy(mod_audio_t *m)
{
    if (!m) return;
    close_track(m);
    m->state.status = CART_AUDIO_IDLE;
    settle(m);
    m->sys.free_fn(m->sys.ctx, m);
}
