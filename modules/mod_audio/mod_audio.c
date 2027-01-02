#include "mod_audio.h"

#include "cart_audio_v1.h"
#include "cart_file_name.h"
#include "decoder.h"

#include <string.h>

#define CHECK_US    50000u
#define RETRY_US    20000u
#define PROGRESS_US 1000000u
#define NEWS        8u
#define STEPS       20 /* asked for and not yet made */

_Static_assert(sizeof(decoder_buf_t) <= MOD_AUDIO_MIN_BYTES, "what a track is charged");
_Static_assert(sizeof(((mod_audio_place_t *)0)->uri) == CART_AUDIO_URI_MAX, "any URI can be kept");

/* The nearest name on one side of another, without a list of them all. */
typedef struct {
    int    way;
    char   from[CART_NAME_BYTES_MAX + 1u];
    char   best[CART_NAME_BYTES_MAX + 1u]; /* "" = none yet */
} nearest_t;

struct mod_audio {
    cart_sys_hal_t  sys;
    cart_file_api_t files;
    cart_dir_api_t  dirs;
    cart_pcm_api_t  pcm;
    cart_notify_t   notify;
    mod_audio_keep_t keep;
    uint32_t        bytes;
    uint32_t        queue_ms;

    /* Under sys's lock. Posting events takes the host's lock inside ours; the
     * host never calls a service with its own held. */
    cart_host_t       *host;
    uint16_t           svc_id;
    cart_audio_state_t state;
    bool               seeking; /* the worker has yet to follow state.position_ms */
    bool               folder;  /* goes on with the next one */
    int8_t             way;     /* -1, 1: how it came to this track, 0 = picked */
    int8_t             steps;   /* the worker has yet to make */
    decoder_buf_t         *buf;     /* set by PLAY, taken back by the worker when nothing plays */
    cart_mem_ticket_t  ticket;
    cart_audio_state_t news[NEWS]; /* state events the worker still has to post */
    uint32_t           news_count;
    uint16_t           uri_len;
    uint8_t            uri[CART_AUDIO_URI_MAX];

    /* Worker only. */
    uint32_t loaded; /* track whose file and output are open, 0 = none */
    void    *file;
    decoder_t dec;
    uint32_t next;    /* frame to hand to the output */
    size_t   pending; /* decoded, the output had no room yet */
    bool     at_end;  /* of the file */
    bool     paused;
    uint64_t progress_at;
    uint8_t  open_uri[CART_AUDIO_URI_MAX];
    nearest_t nearest;

    /* Main thread only. */
    uint32_t kept_track, kept_ms;
    mod_audio_place_t place;
};

static void lock(mod_audio_t *m) { m->sys.lock_fn(m->sys.ctx); }
static void unlock(mod_audio_t *m) { m->sys.unlock_fn(m->sys.ctx); }
static uint64_t now(const mod_audio_t *m) { return m->sys.now_us(m->sys.ctx); }

static uint32_t to_ms(const mod_audio_t *m, uint64_t frames) { return (uint32_t)(frames * 1000u / m->dec.rate); }

static bool is_loaded(const cart_audio_state_t *s)
{
    return s->status == CART_AUDIO_PLAYING || s->status == CART_AUDIO_PAUSED;
}

static bool can_start(const cart_audio_state_t *s)
{
    return s->status == CART_AUDIO_IDLE || s->status == CART_AUDIO_ENDED;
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

/* Locked, with buf and uri in place. */
static void begin(mod_audio_t *m, int way, uint32_t position_ms, uint16_t skipped)
{
    uint32_t track = m->state.track + 1u;
    if (track == 0u) track = 1u;
    m->state = (cart_audio_state_t){
        .track = track, .position_ms = position_ms, .volume = m->state.volume, .skipped = skipped
    };
    m->way = (int8_t)way;
    m->steps = 0;
    m->seeking = false;
    enter(m, CART_AUDIO_LOADING);
}

/* ---- Worker ---- */

static bool look_at(void *to, const char *name, bool is_dir)
{
    nearest_t *n = (nearest_t *)to;
    const size_t len = strlen(name);
    if (is_dir || !cart_name_ok(name, len) || !cart_name_is(name, len, CART_AUDIO_TYPES, sizeof(CART_AUDIO_TYPES) - 1u)) return true;
    const uint8_t *u = (const uint8_t *)name;
    if (cart_name_compare(u, (const uint8_t *)n->from) * n->way <= 0) return true;
    if (n->best[0] != '\0' && cart_name_compare(u, (const uint8_t *)n->best) * n->way >= 0) return true;
    memcpy(n->best, name, len + 1u);
    return true;
}

/* Goes from a track to its neighbour. False if there is none, or if somebody
 * asked for something else meanwhile. */
static bool go_on(mod_audio_t *m, uint32_t track, int way, bool by_hand, bool broken)
{
    if (!m->dirs.scan) return false;
    nearest_t *n = &m->nearest;
    memset(n, 0, sizeof(*n));
    n->way = way;
    lock(m);
    size_t len = m->uri_len;
    memcpy(m->open_uri, m->uri, len);
    unlock(m);
    size_t dir = len;
    while (dir != 0u && m->open_uri[dir - 1u] != '/') --dir; /* with its slash */
    if (len - dir > CART_NAME_BYTES_MAX) return false;
    memcpy(n->from, m->open_uri + dir, len - dir);
    const cart_err_t err = m->dirs.scan(m->dirs.ctx, dir != 0u ? (const char *)m->open_uri : "",
                                        dir != 0u ? dir - 1u : 0u, look_at, n);
    len = strlen(n->best);
    lock(m);
    const bool go = err == CART_OK && len != 0u && dir + len <= CART_AUDIO_URI_MAX && m->state.track == track &&
                    (by_hand ? m->steps != 0 : m->steps == 0 && !m->seeking && !can_start(&m->state));
    if (go) {
        memcpy(m->uri + dir, n->best, len);
        m->uri_len = (uint16_t)(dir + len);
        const int left = by_hand ? m->steps - way : 0;
        begin(m, way, 0u, broken ? (uint16_t)(m->state.skipped + 1u) : 0u);
        m->steps = (int8_t)left;
    } else if (by_hand && m->state.track == track) {
        m->steps = 0;
    }
    unlock(m);
    return go;
}

/* Past damage a folder goes on, unless just this file was picked. */
static bool pass_over(mod_audio_t *m, uint32_t track, cart_err_t err)
{
    if (err != CART_ERR_FAULT && err != CART_ERR_VERSION && err != CART_ERR_NOT_FOUND) return false;
    lock(m);
    const int way = m->folder ? m->way : 0;
    unlock(m);
    return way != 0 && go_on(m, track, way, false, true);
}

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

static void open_track(mod_audio_t *m, uint32_t track, size_t uri_len, decoder_buf_t *buf)
{
    uint64_t size = 0u;
    cart_err_t err = m->files.open(m->files.ctx, (const char *)m->open_uri, uri_len, &m->file, &size);
    if (err == CART_OK) {
        err = decoder_open(&m->dec, &m->files, m->file, size, buf);
        if (err == CART_OK) err = m->pcm.open(m->pcm.ctx, m->dec.rate, m->dec.channels);
        if (err != CART_OK) m->files.close(m->files.ctx, m->file);
    }
    if (err == CART_OK) {
        m->loaded = track;
        m->next = 0u;
        m->pending = 0u;
        m->at_end = false;
        m->paused = false;
        m->progress_at = now(m) + PROGRESS_US;
    } else if (pass_over(m, track, err)) {
        return;
    }
    lock(m);
    if (m->state.track == track && m->state.status == CART_AUDIO_LOADING) { /* still wanted */
        m->state.error = (int32_t)err;
        if (err == CART_OK) {
            m->state.duration_ms = to_ms(m, m->dec.frames);
            m->seeking = m->state.position_ms != 0u; /* where it was left */
            if (m->state.position_ms > m->state.duration_ms) m->state.position_ms = m->state.duration_ms;
        }
        enter(m, err == CART_OK ? CART_AUDIO_PLAYING : CART_AUDIO_ERROR);
    }
    unlock(m);
}

/* Decodes until enough is queued. Damaged stretches end a round early, so that
 * a command never waits for the end of a broken file. */
static cart_err_t fill(mod_audio_t *m, decoder_buf_t *buf, int32_t volume)
{
    const size_t enough = (size_t)((uint64_t)m->dec.rate * m->queue_ms / 1000u);
    size_t queued = m->pcm.queued(m->pcm.ctx);
    while (queued < enough && !m->at_end) {
        if (m->pending == 0u) {
            const cart_err_t err = decoder_read(&m->dec, buf, &m->pending, &m->at_end);
            if (err != CART_OK) return err;
            if (m->pending == 0u) return CART_OK;
            for (size_t i = 0u; volume != 256 && i < m->pending * m->dec.channels; ++i) {
                buf->out[i] = (int16_t)(buf->out[i] * volume / 256);
            }
        }
        const cart_err_t err = m->pcm.write(m->pcm.ctx, buf->out, m->pending);
        if (err == CART_ERR_BUSY) return CART_OK;
        if (err != CART_OK) return err;
        m->next += (uint32_t)m->pending;
        queued += m->pending;
        m->pending = 0u;
    }
    return CART_OK;
}

static void settle(mod_audio_t *m)
{
    void *buf = NULL;
    lock(m);
    if (m->state.status != CART_AUDIO_LOADING && !is_loaded(&m->state) && m->steps == 0) {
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
    if (m->steps != 0) {
        const uint32_t from = m->state.track;
        const int way = m->steps > 0 ? 1 : -1;
        unlock(m);
        (void)go_on(m, from, way, true, false);
        return CART_WORK_NOW;
    }
    const cart_audio_state_t want = m->state;
    const bool folder = m->folder;
    const bool seeking = m->seeking;
    m->seeking = false;
    decoder_buf_t *buf = m->buf; /* ours while the track is loaded: only this thread frees it */
    const size_t uri_len = m->uri_len;
    if (want.status == CART_AUDIO_LOADING) memcpy(m->open_uri, m->uri, uri_len);
    unlock(m);

    if (want.status == CART_AUDIO_LOADING || !is_loaded(&want) || m->loaded != want.track) close_track(m);
    if (want.status == CART_AUDIO_LOADING) {
        open_track(m, want.track, uri_len, buf);
        return CART_WORK_NOW;
    }
    if (m->loaded == 0u) return CART_WORK_IDLE;

    if (seeking) {
        m->pcm.clear(m->pcm.ctx);
        const uint64_t frame = (uint64_t)want.position_ms * m->dec.rate / 1000u;
        m->next = frame < m->dec.frames ? (uint32_t)frame : m->dec.frames;
        m->pending = 0u;
        m->at_end = false;
        decoder_seek(&m->dec, buf, m->next);
    }
    const bool pause = want.status == CART_AUDIO_PAUSED;
    if (pause != m->paused) {
        m->pcm.pause(m->pcm.ctx, pause);
        m->paused = pause;
    }
    if (pause) return CART_WORK_IDLE;

    int32_t volume = (int32_t)want.volume * want.volume * 256 / 10000; /* closer to the ear */
    if (m->pcm.volume) {
        m->pcm.volume(m->pcm.ctx, (uint32_t)volume);
        volume = 256;
    }
    const cart_err_t err = fill(m, buf, volume);
    const size_t queued = m->pcm.queued(m->pcm.ctx);
    const bool ended = m->at_end && m->pending == 0u && queued == 0u;
    const uint32_t position = to_ms(m, m->next - (queued < m->next ? queued : m->next));
    uint32_t wait = CHECK_US;
    if (err != CART_OK ? pass_over(m, want.track, err) : ended && folder && go_on(m, want.track, 1, false, false)) {
        return CART_WORK_NOW;
    }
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
            /* The length may be an estimate that was too short. */
            m->state.position_ms = position < m->state.duration_ms ? position : m->state.duration_ms;
            if (now(m) >= m->progress_at) {
                m->progress_at = now(m) + PROGRESS_US;
                const cart_event_t ev = cart_audio_event_encode(CART_AUDIO_EV_PROGRESS, &m->state, m->svc_id);
                (void)cart_post_event(m->host, &ev); /* the next one makes up for it */
            }
        }
    }
    unlock(m);
    if (wait != CART_WORK_NOW) {
        const uint64_t left_us = (uint64_t)queued * 1000000u / m->dec.rate;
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

/* Comes back locked, with a buffer, if it is CART_OK. */
static cart_err_t lock_with_buf(mod_audio_t *m, cart_host_t *host, uint16_t svc_id)
{
    decoder_buf_t *buf = NULL;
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
            return CART_OK;
        }
        unlock(m);
        /* Only this thread adds buffers, so these will be used. */
        cart_mem_ledger_t *mem = cart_host_memory(host);
        const cart_mem_account_t account = {.svc_id = svc_id, .pool = CART_MEM_BACKGROUND};
        cart_err_t err = cart_mem_reserve(mem, account, m->bytes, &ticket);
        if (err != CART_OK) return err;
        buf = (decoder_buf_t *)m->sys.alloc_fn(m->sys.ctx, sizeof(*buf));
        err = buf ? cart_mem_commit(mem, ticket, m->bytes) : CART_ERR_NOMEM;
        if (err != CART_OK) {
            m->sys.free_fn(m->sys.ctx, buf);
            (void)cart_mem_release(mem, ticket);
            return err;
        }
    }
}

static cart_err_t play_uri(mod_audio_t *m, cart_host_t *host, uint16_t svc_id, const uint8_t *uri, uint16_t len,
                           bool folder, uint32_t *out_track)
{
    const cart_err_t err = lock_with_buf(m, host, svc_id);
    if (err != CART_OK) return err;
    memcpy(m->uri, uri, len);
    m->uri_len = len;
    m->folder = folder;
    begin(m, 0, 0u, 0u);
    *out_track = m->state.track;
    unlock(m);
    cart_notify(&m->notify);
    return CART_OK;
}

static cart_err_t pause_or_resume(mod_audio_t *m, cart_host_t *host, uint16_t svc_id, cart_audio_status_t to)
{
    cart_err_t err = CART_OK;
    lock(m);
    const bool again = to == CART_AUDIO_PLAYING && m->uri_len != 0u && can_start(&m->state);
    if (!again) {
        if (!is_loaded(&m->state)) err = CART_ERR_NOT_FOUND;
        else if (m->state.status != to) enter(m, to);
    }
    unlock(m);
    if (again) {
        err = lock_with_buf(m, host, svc_id);
        if (err != CART_OK) return err;
        /* By now the worker may have found the next one. */
        if (can_start(&m->state)) begin(m, 0, m->state.status == CART_AUDIO_ENDED ? 0u : m->state.position_ms, 0u);
        unlock(m);
    }
    cart_notify(&m->notify);
    return err;
}

static cart_err_t step(mod_audio_t *m, cart_host_t *host, uint16_t svc_id, int way)
{
    lock(m);
    const bool known = m->uri_len != 0u && m->dirs.scan;
    unlock(m);
    if (!known) return CART_ERR_NOT_FOUND;
    const cart_err_t err = lock_with_buf(m, host, svc_id);
    if (err != CART_OK) return err;
    const int steps = m->steps + way;
    m->steps = (int8_t)(steps > STEPS ? STEPS : steps < -STEPS ? -STEPS : steps);
    m->folder = true;
    unlock(m);
    cart_notify(&m->notify);
    return CART_OK;
}

static cart_err_t call_sync(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                            const uint8_t *req, size_t len, uint8_t *resp, size_t *resp_len)
{
    mod_audio_t *m = (mod_audio_t *)ctx;
    cart_wr_t w = cart_wr_init(resp, resp && resp_len ? *resp_len : 0u);
    cart_err_t err = CART_OK;
    if (op == CART_AUDIO_OP_PLAY || op == CART_AUDIO_OP_PLAY_FOLDER) {
        const uint8_t *uri = NULL;
        uint16_t uri_len = 0u;
        uint32_t track = 0u;
        if (!cart_audio_play_decode(req, len, &uri, &uri_len)) return CART_ERR_INVALID;
        if (w.cap < 4u) return CART_ERR_OVERFLOW; /* before anything starts */
        err = play_uri(m, host, account.svc_id, uri, uri_len, op == CART_AUDIO_OP_PLAY_FOLDER, &track);
        if (err != CART_OK) return err;
        cart_wr_u32(&w, track);
        *resp_len = w.len;
        return CART_OK;
    }
    if (op == CART_AUDIO_OP_STEP) {
        int32_t way = 0;
        if (!cart_audio_step_decode(req, len, &way)) return CART_ERR_INVALID;
        err = step(m, host, account.svc_id, (int)way);
        if (err == CART_OK && resp_len) *resp_len = 0u;
        return err;
    }

    cart_rd_t r = cart_rd_init(req, len);
    uint32_t to = 0u;
    uint8_t volume = 0u;
    if (op == CART_AUDIO_OP_SEEK) to = cart_rd_u32(&r);
    if (op == CART_AUDIO_OP_SET_VOLUME ? !cart_audio_volume_decode(req, len, &volume) : !cart_rd_done(&r)) {
        return CART_ERR_INVALID;
    }
    if (op == CART_AUDIO_OP_PAUSE || op == CART_AUDIO_OP_RESUME) {
        err = pause_or_resume(m, host, account.svc_id, op == CART_AUDIO_OP_PAUSE ? CART_AUDIO_PAUSED : CART_AUDIO_PLAYING);
        if (err == CART_OK && resp_len) *resp_len = 0u;
        return err;
    }
    lock(m);
    cart_audio_state_t *s = &m->state;
    switch (op) {
    case CART_AUDIO_OP_STOP:
        s->position_ms = s->duration_ms = 0u;
        s->error = 0;
        m->steps = 0;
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
    case CART_AUDIO_OP_GET_URI:
        if (s->track == 0u) err = CART_ERR_NOT_FOUND;
        else cart_audio_play_encode(&w, (const char *)m->uri, m->uri_len);
        break;
    default:
        err = CART_ERR_INVALID;
        break;
    }
    unlock(m);
    if (err != CART_OK) return err;
    if (w.bad) return CART_ERR_OVERFLOW;
    if (resp_len) *resp_len = w.len;
    if (op != CART_AUDIO_OP_GET_STATE && op != CART_AUDIO_OP_GET_URI) cart_notify(&m->notify);
    return CART_OK;
}

uint8_t mod_audio_volume(mod_audio_t *m)
{
    lock(m);
    const uint8_t volume = m->state.volume;
    unlock(m);
    return volume;
}

bool mod_audio_is_playing(mod_audio_t *m)
{
    lock(m);
    const bool on = m->state.status == CART_AUDIO_PLAYING || m->state.status == CART_AUDIO_LOADING;
    unlock(m);
    return on;
}

void mod_audio_name(mod_audio_t *m, char *out, size_t cap)
{
    if (cap == 0u) return;
    lock(m);
    const bool on = m->state.status == CART_AUDIO_PLAYING || m->state.status == CART_AUDIO_LOADING;
    size_t from = on ? m->uri_len : 0u, end = from;
    while (from != 0u && m->uri[from - 1u] != '/') --from;
    for (size_t i = end; i > from + 1u; --i) {
        if (m->uri[i - 1u] != '.') continue;
        end = i - 1u;
        break;
    }
    size_t n = end - from;
    if (n > cap - 1u) { /* not within a character */
        n = cap - 1u;
        while (n != 0u && (m->uri[from + n] & 0xC0u) == 0x80u) --n;
    }
    memcpy(out, m->uri + from, n);
    unlock(m);
    out[n] = '\0';
}

void mod_audio_set_volume(mod_audio_t *m, cart_host_t *host, uint8_t volume)
{
    lock(m);
    m->state.volume = volume < 100u ? volume : 100u;
    const cart_audio_state_t s = m->state;
    unlock(m);
    cart_notify(&m->notify);
    uint16_t svc_id = 0u;
    if (!host || cart_bind_service(host, CART_AUDIO_SERVICE, CART_AUDIO_VERSION, &svc_id) != CART_OK) return;
    const cart_event_t ev = cart_audio_event_encode(CART_AUDIO_EV_PROGRESS, &s, svc_id);
    (void)cart_post_event(host, &ev);
}

void mod_audio_toggle(mod_audio_t *m, cart_host_t *host)
{
    uint16_t svc_id = 0u;
    if (cart_bind_service(host, CART_AUDIO_SERVICE, CART_AUDIO_VERSION, &svc_id) != CART_OK) return;
    lock(m);
    const bool playing = m->state.status == CART_AUDIO_PLAYING;
    unlock(m);
    (void)pause_or_resume(m, host, svc_id, playing ? CART_AUDIO_PAUSED : CART_AUDIO_PLAYING);
}

void mod_audio_step(mod_audio_t *m, cart_host_t *host, int way)
{
    uint16_t svc_id = 0u;
    if (cart_bind_service(host, CART_AUDIO_SERVICE, CART_AUDIO_VERSION, &svc_id) != CART_OK) return;
    (void)step(m, host, svc_id, way);
}

bool mod_audio_park(mod_audio_t *m)
{
    lock(m);
    m->steps = 0;
    if (is_loaded(&m->state) || m->state.status == CART_AUDIO_LOADING) enter(m, CART_AUDIO_IDLE);
    const bool closed = !m->buf; /* which the worker takes back last */
    unlock(m);
    cart_notify(&m->notify);
    return closed;
}

/* What fails to play does not take the place of what did. */
uint32_t mod_audio_tick(mod_audio_t *m)
{
    if (!m->keep.save) return UINT32_MAX;
    mod_audio_place_t *const p = &m->place;
    lock(m);
    const cart_audio_state_t s = m->state;
    const bool placed = m->uri_len != 0u && (is_loaded(&s) || can_start(&s));
    const uint32_t at = s.status == CART_AUDIO_ENDED ? 0u : s.position_ms;
    const uint32_t moved = at > m->kept_ms ? at - m->kept_ms : m->kept_ms - at;
    const bool new_uri = s.track != m->kept_track;
    const bool due = placed && (new_uri || moved >= (s.status == CART_AUDIO_PLAYING ? MOD_AUDIO_KEEP_MS : 1u));
    if (due) {
        p->position_ms = at;
        p->duration_ms = s.duration_ms;
        p->uri_len = m->uri_len;
        memcpy(p->uri, m->uri, m->uri_len);
    }
    unlock(m);
    if (due) {
        m->kept_track = s.track;
        m->kept_ms = at;
        m->keep.save(m->keep.ctx, p, new_uri);
    }
    if (!placed || s.status != CART_AUDIO_PLAYING) return UINT32_MAX;
    return due ? MOD_AUDIO_KEEP_MS : MOD_AUDIO_KEEP_MS - moved;
}

static void recall(mod_audio_t *m)
{
    mod_audio_place_t *const p = &m->place;
    if (!m->keep.load || !m->keep.load(m->keep.ctx, p) || p->uri_len == 0u || p->uri_len > sizeof(p->uri) ||
        !cart_utf8_valid(p->uri, p->uri_len)) {
        return;
    }
    memcpy(m->uri, p->uri, p->uri_len);
    m->uri_len = p->uri_len;
    m->folder = true;
    m->state.track = m->kept_track = 1u;
    m->state.position_ms = m->kept_ms = p->position_ms;
    m->state.duration_ms = p->duration_ms;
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
    if (!cfg || !cfg->sys || !cfg->files.open || !cfg->pcm.open || !out || cfg->volume > 100u ||
        (cfg->bytes != 0u && cfg->bytes < MOD_AUDIO_MIN_BYTES)) {
        return CART_ERR_INVALID;
    }
    mod_audio_t *m = (mod_audio_t *)cfg->sys->alloc_fn(cfg->sys->ctx, sizeof(*m));
    if (!m) return CART_ERR_NOMEM;
    memset(m, 0, sizeof(*m));
    m->sys = *cfg->sys;
    m->files = cfg->files;
    m->dirs = cfg->dirs;
    m->pcm = cfg->pcm;
    m->notify = cfg->notify;
    m->keep = cfg->keep;
    m->bytes = cfg->bytes != 0u ? cfg->bytes : MOD_AUDIO_BYTES;
    m->queue_ms = cfg->queue_ms != 0u ? cfg->queue_ms : MOD_AUDIO_QUEUE_MS;
    m->state.volume = cfg->volume;
    recall(m);
    *out = m;
    return CART_OK;
}

void mod_audio_destroy(mod_audio_t *m)
{
    if (!m) return;
    close_track(m);
    if (is_loaded(&m->state)) m->state.status = CART_AUDIO_PAUSED; /* kept to the millisecond */
    (void)mod_audio_tick(m);
    m->state.status = CART_AUDIO_IDLE;
    m->steps = 0;
    settle(m);
    m->sys.free_fn(m->sys.ctx, m);
}
