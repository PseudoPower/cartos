#include "wk_priv.h"

#include "ikb/ikb_codec.h"

#include <string.h>

#define JOBS      8u
#define WANTED    4u
#define DIR       "/cartos/weread"
#define HIDDEN    "cartos_thoughts" /* key of the net's store: "0" if not to be shown */
#define BATCH     20u /* books in one request */
#define BOOKS_MAX 4096u
#define FRESH_S   86400u /* what others say is asked for again after this */
#define CODE_MAX  480u   /* side of the code to scan */
#define RETRY_US  50000u
#define POLL_US   1000000u /* at most one question about a code in this time */

/* What an application gets: a picture or bytes, charged to it. */
typedef struct {
    cart_surface_desc_t surface; /* first: a handle points here, or to blob */
    cart_blob_desc_t    blob;
    atomic_uint         users;
    mod_weread_t       *m;
    cart_mem_ledger_t  *ledger;
    cart_mem_ticket_t   ticket;
    uint8_t             data[];
} result_t;

typedef struct {
    uint16_t op;
    uint32_t req_id, app_gen, svc_id;
    uint32_t a, b, c;
    char     id[CART_WEREAD_ID_MAX + 1u];
} job_t;

typedef struct {
    uint32_t id, title, author; /* in text */
    uint8_t  flags, percent;
    int64_t  read; /* when last */
} entry_t;

typedef struct {
    atomic_uint users;
    uint32_t    count, cap, used, text_cap;
    entry_t    *entry;
    char       *text;
} shelf_t;

struct mod_weread {
    cart_sys_hal_t   sys;
    mod_weread_cfg_t cfg;
    atomic_uint      alive; /* books and results in the hands of others */
    atomic_bool      busy, stopped;
    /* Under sys's lock. */
    cart_host_t     *host;
    cart_mem_account_t account;
    job_t            job[JOBS];
    uint32_t         queued;
    bool             started;  /* somebody has come */
    bool             polling;  /* a code is waiting to be scanned */
    bool             download;
    bool             hidden;
    bool             in;       /* logged in, whatever login says meanwhile */
    bool             chosen;   /* hidden is to be written down */
    bool             news;     /* not told yet */
    bool             late;     /* the server has more chapters of book than were asked for */
    bool             idling;   /* the worker is at something that can be done again */
    bool             yield;    /* and has been interrupted */
    uint32_t         marked[WANTED]; /* chapters + 1 whose marks are news */
    uint32_t         wanted[WANTED]; /* chapters + 1 to ask thoughts for */
    cart_weread_state_t state;
    shelf_t         *shelf;
    wk_book_t       *book;     /* opened last */
    /* The worker's. */
    wr_client_t     *client;
    wr_qr_session_t  code;
    wk_notes_t       notes;
    uint32_t         asked;    /* download: where to go on */
    uint64_t         poll_at;
    struct {
        wr_book_t         book;
        wr_chapter_t      chapter;
        wr_session_t      session;
        wr_ikc_resolved_t where;
        wr_ikb_stdio_chapter_t file;
        char              path[WR_MAX_COVER_URL_LEN + CART_BOOK_PATH + 128u];
        char              wx[256];
    } w;
};

static void lock(mod_weread_t *m) { m->sys.lock_fn(m->sys.ctx); }
static void unlock(mod_weread_t *m) { m->sys.unlock_fn(m->sys.ctx); }
static void *get(mod_weread_t *m, size_t n) { return m->sys.alloc_fn(m->sys.ctx, n); }
static void give(mod_weread_t *m, void *p) { m->sys.free_fn(m->sys.ctx, p); }

static void news(mod_weread_t *m)
{
    lock(m);
    m->news = true;
    unlock(m);
}

static cart_err_t error_of(wr_err_t rc)
{
    switch (rc) {
    case WR_OK:                   return CART_OK;
    case WR_ERR_INVALID_ARG:      return CART_ERR_INVALID;
    case WR_ERR_NOMEM:            return CART_ERR_NOMEM;
    case WR_ERR_HTTP:
    case WR_ERR_ABORTED:          return CART_ERR_IO;
    case WR_ERR_NOT_LOGGED_IN:
    case WR_ERR_AUTH_EXPIRED:
    case WR_ERR_CAPTCHA_REQUIRED: return CART_ERR_DENIED;
    case WR_ERR_NEED_PAY:         return CART_ERR_QUOTA;
    case WR_ERR_BOOK_SOLDOUT:     return CART_ERR_NOT_FOUND;
    default:                      return CART_ERR_FAULT;
    }
}

/* Remembers whether the server still knows the account. */
static wr_err_t heard(mod_weread_t *m, wr_err_t rc)
{
    if (rc != WR_OK && rc != WR_ERR_AUTH_EXPIRED) return rc;
    lock(m);
    const uint32_t flags = m->state.flags;
    m->state.flags = rc == WR_OK ? flags & ~(uint32_t)CART_WEREAD_EXPIRED : flags | (uint32_t)CART_WEREAD_EXPIRED;
    m->news = m->news || m->state.flags != flags;
    unlock(m);
    return rc;
}

static void cancel(mod_weread_t *m, bool on)
{
    if (m->cfg.cancel) m->cfg.cancel(m->cfg.net->ctx, on);
}

/* Both under the lock. */
static bool waiting(const mod_weread_t *m)
{
    for (uint32_t i = 0u; i < m->queued; ++i) {
        if (m->job[i].op != CART_WEREAD_OP_REFRESH) return true;
    }
    return false;
}

static void interrupt(mod_weread_t *m)
{
    m->yield = true;
    cancel(m, true);
}

/* True once: the same request may work now. */
static bool renewed(mod_weread_t *m, wr_err_t rc, const char *what, bool *tried)
{
    if (rc != WR_ERR_AUTH_EXPIRED || *tried || !wr_client_is_logged_in(m->client)) return false;
    *tried = true;
    lock(m); /* a new token must not get lost on the way */
    const bool idling = m->idling;
    m->idling = false;
    unlock(m);
    rc = wr_auth_refresh(m->client, what);
    lock(m);
    m->idling = idling;
    if (idling && waiting(m)) interrupt(m);
    unlock(m);
    return rc == WR_OK;
}

static uint64_t now_s(const mod_weread_t *m) { return (uint64_t)(m->cfg.net->now_ms(m->cfg.net->ctx) / 1000); }

static bool is_fresh(const mod_weread_t *m, uint64_t fetched)
{
    const uint64_t now = now_s(m);
    return fetched != 0u && now >= fetched && now - fetched < FRESH_S;
}

/* At most max bytes, between characters. Nothing of what is not UTF-8. */
static uint16_t cut_text(const char *s, size_t max)
{
    size_t n = strlen(s);
    if (n > max) {
        n = max;
        while (n != 0u && ((uint8_t)s[n] & 0xC0u) == 0x80u) --n;
    }
    return cart_utf8_valid((const uint8_t *)s, n) ? (uint16_t)n : 0u;
}

static void copy_text(char *to, size_t cap, const char *s)
{
    const size_t n = cut_text(s, cap - 1u);
    memcpy(to, s, n);
    memset(to + n, 0, cap - n);
}

static size_t append(char *to, size_t at, size_t cap, const char *s)
{
    const size_t n = strlen(s);
    if (at + n + 1u > cap) return cap; /* and stays there */
    memcpy(to + at, s, n + 1u);
    return at + n;
}

static size_t append_number(char *to, size_t at, size_t cap, uint32_t v)
{
    char s[11];
    size_t i = sizeof(s) - 1u;
    s[i] = '\0';
    do s[--i] = (char)('0' + (char)(v % 10u)); while ((v /= 10u) != 0u);
    return append(to, at, cap, s + i);
}

/* ---- Results ---- */

static void result_drop(result_t *r)
{
    if (!r || atomic_fetch_sub_explicit(&r->users, 1u, memory_order_acq_rel) != 1u) return;
    mod_weread_t *m = r->m;
    cart_mem_ledger_t *ledger = r->ledger;
    const cart_mem_ticket_t ticket = r->ticket;
    give(m, r);
    (void)cart_mem_release(ledger, ticket);
    atomic_fetch_sub(&m->alive, 1u);
}

static void surface_retain(const cart_surface_desc_t *s)
{
    atomic_fetch_add_explicit(&((result_t *)(uintptr_t)s)->users, 1u, memory_order_relaxed);
}
static void surface_release(const cart_surface_desc_t *s) { result_drop((result_t *)(uintptr_t)s); }
static void result_dtor(void *ptr, void *ctx)
{
    (void)ptr;
    result_drop((result_t *)ctx);
}

static cart_err_t result_new(mod_weread_t *m, uint32_t app_gen, size_t n, result_t **out)
{
    lock(m);
    cart_host_t *host = m->host;
    cart_mem_account_t account = m->account;
    unlock(m);
    if (account.app_gen != app_gen) return CART_ERR_STALE;
    cart_mem_ledger_t *ledger = cart_host_memory(host);
    cart_mem_ticket_t ticket = 0u;
    const size_t bytes = sizeof(result_t) + n;
    cart_err_t err = cart_mem_reserve(ledger, account, bytes, &ticket);
    if (err != CART_OK) return err;
    result_t *r = (result_t *)get(m, bytes);
    err = r ? cart_mem_commit(ledger, ticket, bytes) : CART_ERR_NOMEM;
    if (err != CART_OK) {
        give(m, r);
        (void)cart_mem_release(ledger, ticket);
        return err;
    }
    memset(r, 0, sizeof(*r));
    atomic_init(&r->users, 1u);
    r->m = m;
    r->ledger = ledger;
    r->ticket = ticket;
    atomic_fetch_add(&m->alive, 1u);
    *out = r;
    return CART_OK;
}

/* ---- The shelf ---- */

static void shelf_drop(mod_weread_t *m, shelf_t *s)
{
    if (!s || atomic_fetch_sub_explicit(&s->users, 1u, memory_order_acq_rel) != 1u) return;
    give(m, s->entry);
    give(m, s->text);
    give(m, s);
}

typedef struct {
    mod_weread_t *m;
    shelf_t      *s;
    bool          full; /* no memory */
} shelving_t;

static uint32_t keep_text(shelving_t *k, const char *s, size_t max)
{
    const uint32_t n = cut_text(s, max), at = k->s->used;
    void *text = k->s->text;
    if (!wk_grow(&k->m->sys, &text, &k->s->text_cap, at + n + 1u, 1u)) {
        k->full = true;
        return 0u;
    }
    k->s->text = (char *)text;
    for (uint32_t i = 0u; i < n; ++i) k->s->text[at + i] = (uint8_t)s[i] < 0x20u ? ' ' : s[i]; /* for one line */
    k->s->text[at + n] = '\0';
    k->s->used += n + 1u;
    return at;
}

static bool on_shelf(const wr_book_t *b, void *ctx)
{
    shelving_t *k = (shelving_t *)ctx;
    shelf_t *s = k->s;
    void *entry = s->entry;
    if (s->count == BOOKS_MAX) return false;
    if (b->book_id[0] == '\0' || cut_text(b->book_id, CART_WEREAD_ID_MAX) != strlen(b->book_id)) return true;
    if (!wk_grow(&k->m->sys, &entry, &s->cap, s->count + 1u, sizeof(*s->entry))) {
        k->full = true;
        return false;
    }
    s->entry = (entry_t *)entry;
    entry_t e = {.read = b->read_update_time, .percent = (uint8_t)(b->progress_percent < 0 ? 0 : b->progress_percent > 100 ? 100 : b->progress_percent)};
    const bool can = b->format == WR_FORMAT_EPUB || b->format == WR_FORMAT_TXT;
    e.flags = can && b->soldout == 0 ? CART_WEREAD_BOOK_READABLE : 0u;
    e.id = keep_text(k, b->book_id, CART_WEREAD_ID_MAX);
    e.title = keep_text(k, b->title, 255u);
    e.author = keep_text(k, b->author, 255u);
    if (k->full) return false;
    /* Last read first; those read at the same time as the server has them. */
    uint32_t at = s->count;
    while (at != 0u && s->entry[at - 1u].read < e.read) --at;
    memmove(&s->entry[at + 1u], &s->entry[at], (s->count - at) * sizeof(e));
    s->entry[at] = e;
    ++s->count;
    return true;
}

static wr_err_t load_shelf(mod_weread_t *m)
{
    shelving_t k = {.m = m, .s = (shelf_t *)get(m, sizeof(shelf_t))};
    if (!k.s) return WR_ERR_NOMEM;
    *k.s = (shelf_t){0};
    atomic_init(&k.s->users, 1u);
    wr_err_t rc = wr_store_load_shelf(m->client, on_shelf, &k);
    if (k.full) rc = WR_ERR_NOMEM;
    if (rc != WR_OK && rc != WR_ERR_ABORTED) {
        shelf_drop(m, k.s);
        return rc;
    }
    lock(m);
    shelf_t *old = m->shelf;
    m->shelf = k.s;
    m->state.books = k.s->count;
    m->news = true;
    unlock(m);
    shelf_drop(m, old);
    return WR_OK;
}

typedef struct {
    mod_weread_t *m;
    char        (*id)[WR_MAX_BOOK_ID_LEN];
    wr_book_t    *book;
    uint32_t      ids, id_cap, books, book_cap;
    bool          full;
} sync_t;

static bool on_id(const wr_shelf_id_t *item, void *ctx)
{
    sync_t *s = (sync_t *)ctx;
    void *id = s->id;
    if (s->ids == BOOKS_MAX) return false;
    if (!wk_grow(&s->m->sys, &id, &s->id_cap, s->ids + 1u, sizeof(*s->id))) {
        s->full = true;
        return false;
    }
    s->id = (char (*)[WR_MAX_BOOK_ID_LEN])id;
    memcpy(s->id[s->ids++], item->book_id, sizeof(*s->id));
    return true;
}

static bool on_book(const wr_book_t *b, void *ctx)
{
    sync_t *s = (sync_t *)ctx;
    void *book = s->book;
    if (s->books == BOOKS_MAX) return false;
    if (!wk_grow(&s->m->sys, &book, &s->book_cap, s->books + 1u, sizeof(*s->book))) {
        s->full = true;
        return false;
    }
    s->book = (wr_book_t *)book;
    s->book[s->books++] = *b;
    return true;
}

static wr_err_t sync_books(sync_t *s)
{
    mod_weread_t *m = s->m;
    const char *some[BATCH];
    bool tried = false;
    wr_err_t rc;
    do {
        s->ids = 0u;
        rc = wr_shelf_sync_ids(m->client, 0, on_id, s, NULL, NULL);
    } while (renewed(m, rc, "/shelf/sync", &tried));
    for (uint32_t i = 0u; rc == WR_OK && !s->full && i < s->ids;) {
        uint32_t n = 0u;
        while (n < BATCH && i + n < s->ids) {
            some[n] = s->id[i + n];
            ++n;
        }
        const uint32_t before = s->books;
        rc = wr_shelf_fetch_books(m->client, some, n, on_book, s);
        if (renewed(m, rc, "/shelf/syncbook", &tried)) {
            s->books = before;
            continue;
        }
        i += n;
    }
    if (s->full) return WR_ERR_NOMEM;
    /* An answer without any of them is none. */
    return rc == WR_OK && s->ids != 0u && s->books == 0u ? WR_ERR_SERVER : rc;
}

static wr_err_t refresh(mod_weread_t *m)
{
    sync_t s = {.m = m};
    if (!wr_client_is_logged_in(m->client)) return WR_ERR_NOT_LOGGED_IN;
    wr_err_t rc = heard(m, sync_books(&s));
    if (rc == WR_OK) rc = wr_store_save_shelf(m->client, s.book ? s.book : &m->w.book, s.books);
    give(m, s.id);
    give(m, s.book);
    return rc == WR_OK ? load_shelf(m) : rc;
}

/* ---- Login ---- */

static void set_login(mod_weread_t *m, cart_weread_login_t to)
{
    lock(m);
    m->news = m->news || m->state.login != to;
    m->state.login = to;
    m->polling = to == CART_WEREAD_CODE || to == CART_WEREAD_SCANNED;
    unlock(m);
}

static void book_drop(wk_book_t *b);

static void logged_in(mod_weread_t *m)
{
    wr_client_get_session(m->client, &m->w.session);
    lock(m);
    wk_book_t *book = m->book; /* may be of another account */
    m->book = NULL;
    m->download = false;
    m->in = true;
    m->state.chapters = m->state.ready = m->state.failed = 0u;
    copy_text(m->state.name, sizeof(m->state.name), m->w.session.user_name);
    m->state.flags &= ~(uint32_t)(CART_WEREAD_EXPIRED | CART_WEREAD_DOWNLOADING);
    m->news = true;
    unlock(m);
    book_drop(book);
    memset(&m->w.session, 0, sizeof(m->w.session));
    (void)load_shelf(m); /* of the time before, if there is one */
    set_login(m, CART_WEREAD_IN);
}

/* The first thing. Without memory it is tried again. */
static bool start(mod_weread_t *m)
{
    if (m->client) return true;
    const wr_config_t cfg = {.base_url = m->cfg.base_url};
    m->client = wr_client_create(m->cfg.net, &cfg);
    if (!m->client) return false;
    size_t n = append(m->w.path, 0u, sizeof(m->w.path), m->cfg.root);
    n = append(m->w.path, n, sizeof(m->w.path), DIR);
    if (n == sizeof(m->w.path) || wr_store_ensure_dir(m->w.path) != WR_OK || wr_client_set_cache_dir(m->client, m->w.path) != WR_OK) {
        wr_client_destroy(m->client);
        m->client = NULL;
        return false;
    }
    char shown[4] = "";
    const bool hidden = m->cfg.net->kv_get && m->cfg.net->kv_get(m->cfg.net->ctx, HIDDEN, shown, sizeof(shown)) && shown[0] == '0';
    lock(m);
    if (!m->chosen) m->hidden = hidden;
    if (!m->hidden) m->state.flags |= (uint32_t)CART_WEREAD_THOUGHTS;
    unlock(m);
    if (wr_client_is_logged_in(m->client)) logged_in(m);
    else set_login(m, CART_WEREAD_OUT);
    return true;
}

/* The code black on white, one bit each. */
static cart_err_t take_picture(mod_weread_t *m, uint32_t app_gen, result_t **out)
{
    uint8_t *grey = (uint8_t *)get(m, CODE_MAX * CODE_MAX);
    uint16_t side = 0u;
    if (!grey) return CART_ERR_NOMEM;
    cart_err_t err = m->cfg.picture && m->cfg.picture(m->cfg.picture_ctx, m->code.qr_image, m->code.qr_image_len, CODE_MAX, grey, &side) &&
                     side != 0u && side <= CODE_MAX ? CART_OK : CART_ERR_FAULT;
    const uint32_t row = (side + 7u) / 8u;
    result_t *r = NULL;
    if (err == CART_OK) err = result_new(m, app_gen, row * side, &r);
    if (err == CART_OK) {
        memset(r->data, 0, row * side);
        for (uint32_t i = 0u; i < (uint32_t)side * side; ++i) {
            const uint32_t x = i % side, y = i / side;
            if (grey[i] >= 128u) r->data[y * row + x / 8u] |= (uint8_t)(0x80u >> x % 8u);
        }
        r->surface = (cart_surface_desc_t){
            .width = side, .height = side, .stride = (uint16_t)row, .fmt = CART_PIX_I1, .refresh_hint = CART_REFRESH_QUALITY,
            .pixels = r->data, .pixel_bytes = row * side, .retain = surface_retain, .release = surface_release
        };
        *out = r;
    }
    give(m, grey);
    return err;
}

static cart_err_t login(mod_weread_t *m, uint32_t app_gen, result_t **out)
{
    wr_qr_session_free(m->client, &m->code);
    cart_err_t err = error_of(wr_auth_start_qr(m->client, &m->code));
    if (err == CART_OK) err = take_picture(m, app_gen, out);
    if (err == CART_OK) set_login(m, CART_WEREAD_CODE);
    return err;
}

static void poll_login(mod_weread_t *m)
{
    wr_qr_status_t status = WR_QR_ERROR;
    wr_err_t rc = wr_auth_poll_qr(m->client, &m->code, &status, m->w.wx, sizeof(m->w.wx));
    lock(m);
    const bool still = m->polling, other = m->queued != 0u;
    unlock(m);
    if (!still || (rc != WR_OK && other)) return; /* called off, or only interrupted */
    if (rc == WR_OK && status == WR_QR_WAITING) return;
    if (rc == WR_OK && status == WR_QR_SCANNED) {
        set_login(m, CART_WEREAD_SCANNED);
        return;
    }
    if (rc == WR_OK && status == WR_QR_CONFIRMED) {
        rc = wr_auth_login(m->client, m->w.wx);
        memset(m->w.wx, 0, sizeof(m->w.wx));
        if (rc == WR_OK) {
            logged_in(m);
            return;
        }
        status = WR_QR_ERROR;
    }
    set_login(m, rc == WR_OK && status == WR_QR_TIMEOUT ? CART_WEREAD_TOO_LATE
                 : rc == WR_OK && status == WR_QR_CANCELED ? CART_WEREAD_REFUSED : CART_WEREAD_FAILED);
}

/* ---- Books ---- */

static void marks_drop(mod_weread_t *m, wk_marks_t *k)
{
    if (k && atomic_fetch_sub_explicit(&k->users, 1u, memory_order_acq_rel) == 1u) give(m, k);
}

static void book_drop(wk_book_t *b)
{
    if (!b || atomic_fetch_sub_explicit(&b->users, 1u, memory_order_acq_rel) != 1u) return;
    mod_weread_t *m = b->m;
    for (uint32_t i = 0u; i < WK_KEPT; ++i) marks_drop(m, b->kept[i].marks);
    give(m, b->titles);
    give(m, b->ch);
    give(m, b);
}

size_t wk_chapter_path(const wk_book_t *b, uint32_t chapter, const char *ending, char out[CART_BOOK_PATH])
{
    const uint32_t uid = b->ch[chapter].uid;
    size_t n = append(out, 0u, CART_BOOK_PATH, b->dir);
    n = append_number(out, n, CART_BOOK_PATH, uid / 256u);
    n = append(out, n, CART_BOOK_PATH, "/");
    n = append_number(out, n, CART_BOOK_PATH, uid);
    n = append(out, n, CART_BOOK_PATH, b->txt ? "t." : ".");
    return append(out, n, CART_BOOK_PATH, ending);
}

typedef struct {
    mod_weread_t *m;
    wk_book_t    *b;
    uint32_t      cap, used, text_cap;
    bool          full;
} catalog_t;

static bool on_chapter(const wr_chapter_t *c, void *ctx)
{
    catalog_t *k = (catalog_t *)ctx;
    wk_book_t *b = k->b;
    if (c->chapter_uid < 0) return true;
    const uint32_t n = cut_text(c->title, CART_BOOK_TITLE - 1u);
    void *ch = b->ch, *titles = b->titles;
    if (b->count == WK_CHAPTERS || !wk_grow(&k->m->sys, &ch, &k->cap, b->count + 1u, sizeof(*b->ch))) {
        k->full = true;
        return false;
    }
    b->ch = (wk_chapter_t *)ch;
    if (!wk_grow(&k->m->sys, &titles, &k->text_cap, k->used + n + 1u, 1u)) {
        k->full = true;
        return false;
    }
    b->titles = (char *)titles;
    memcpy(b->titles + k->used, c->title, n);
    b->titles[k->used + n] = '\0';
    wk_chapter_t *to = &b->ch[b->count++];
    *to = (wk_chapter_t){
        .uid = (uint32_t)c->chapter_uid, .words = c->word_count > 0 ? (uint32_t)c->word_count : 0u, .title = k->used,
        .level = (uint16_t)(c->level > 1 ? c->level - 1 : 0)
    };
    atomic_init(&to->size, 0u);
    k->used += n + 1u;
    return true;
}

static wr_err_t read_catalog(mod_weread_t *m, wk_book_t *b)
{
    give(m, b->ch);
    give(m, b->titles);
    b->ch = NULL;
    b->titles = NULL;
    b->count = 0u;
    catalog_t k = {.m = m, .b = b};
    const wr_err_t rc = wr_store_load_catalog(m->client, &b->info, on_chapter, &k);
    return k.full ? WR_ERR_NOMEM : rc == WR_OK && b->count == 0u ? WR_ERR_SERVER : rc;
}

/* All rows with their long addresses, packed until they are in a file. */
typedef struct {
    mod_weread_t *m;
    uint8_t      *row; /* wr_chapter_t up to title, and two strings */
    uint32_t      used, cap, count, at;
    bool          full;
} rows_t;

#define ROW_FIXED offsetof(wr_chapter_t, title)

static bool on_row(const wr_chapter_t *c, void *ctx)
{
    rows_t *r = (rows_t *)ctx;
    const uint32_t title = (uint32_t)strlen(c->title) + 1u, tar = (uint32_t)strlen(c->tar) + 1u;
    void *row = r->row;
    if (!wk_grow(&r->m->sys, &row, &r->cap, r->used + (uint32_t)ROW_FIXED + title + tar, 1u)) {
        r->full = true;
        return false;
    }
    r->row = (uint8_t *)row;
    memcpy(r->row + r->used, c, ROW_FIXED);
    memcpy(r->row + r->used + ROW_FIXED, c->title, title);
    memcpy(r->row + r->used + ROW_FIXED + title, c->tar, tar);
    r->used += (uint32_t)ROW_FIXED + title + tar;
    ++r->count;
    return true;
}

static bool next_row(size_t index, wr_chapter_t *out, void *ctx)
{
    rows_t *r = (rows_t *)ctx;
    (void)index; /* one after the other */
    if (r->at >= r->used) return false;
    memset(out, 0, sizeof(*out));
    memcpy(out, r->row + r->at, ROW_FIXED);
    const char *title = (const char *)r->row + r->at + ROW_FIXED;
    const size_t n = strlen(title) + 1u, tar = strlen(title + n) + 1u;
    memcpy(out->title, title, n);
    memcpy(out->tar, title + n, tar);
    r->at += (uint32_t)(ROW_FIXED + n + tar);
    return true;
}

static wr_err_t fetch_catalog(mod_weread_t *m, const wr_book_t *info)
{
    rows_t r = {.m = m};
    bool tried = false;
    wr_err_t rc;
    do {
        r.used = r.count = 0u;
        rc = wr_book_get_chapters(m->client, info->book_id, 0, on_row, &r, NULL);
    } while (renewed(m, rc, "/book/chapterInfos", &tried));
    rc = heard(m, r.full ? WR_ERR_NOMEM : rc);
    if (rc == WR_OK && r.count == 0u) rc = WR_ERR_SERVER;
    if (rc == WR_OK) rc = wr_store_save_catalog_stream(m->client, info, r.count, next_row, &r);
    give(m, r.row);
    return rc;
}

typedef struct {
    const char *id;
    wr_book_t  *out;
    bool        found;
} find_t;

static bool on_find(const wr_book_t *b, void *ctx)
{
    find_t *f = (find_t *)ctx;
    if (strcmp(b->book_id, f->id) != 0) return true;
    *f->out = *b;
    f->found = true;
    return false;
}

/* Where its chapters are. Every one has the same beginning. */
static bool find_dir(mod_weread_t *m, wk_book_t *b)
{
    const size_t root = strlen(m->cfg.root) + 1u;
    if (wr_ikc_chapter_path(m->client, &b->info, 0, m->w.path, sizeof(m->w.path)) != WR_OK) return false;
    const size_t n = strlen(m->w.path), tail = strlen(b->txt ? "0/0t.ikc" : "0/0.ikc");
    if (n <= root + tail || n - root - tail + 40u > sizeof(b->dir)) return false;
    memcpy(b->dir, m->w.path + root, n - root - tail);
    return true;
}

static wr_err_t look_up_chapters(mod_weread_t *m, wk_book_t *b)
{
    uint32_t n = 0u;
    wk_ready_load(b, &m->sys, &m->cfg);
    for (uint32_t i = 0u; i < b->count; ++i) n += atomic_load(&b->ch[i].size) == 0u ? 1u : 0u;
    if (n == 0u) return WR_OK;
    /* The others may have come from elsewhere. */
    int32_t *uid = (int32_t *)get(m, n * sizeof(*uid));
    wr_ikc_chapter_status_t *is = (wr_ikc_chapter_status_t *)get(m, n * sizeof(*is));
    wr_ikb_batch_report_t report;
    wr_err_t rc = uid && is ? WR_OK : WR_ERR_NOMEM;
    for (uint32_t i = 0u, k = 0u; rc == WR_OK && i < b->count; ++i) {
        if (atomic_load(&b->ch[i].size) == 0u) uid[k++] = (int32_t)b->ch[i].uid;
    }
    if (rc == WR_OK) rc = wr_ikb_resolve_chapters_batch_ex(m->client, &b->info, uid, n, NULL, is, NULL, &report);
    for (uint32_t i = 0u, k = 0u; rc == WR_OK && i < b->count; ++i) {
        if (atomic_load(&b->ch[i].size) != 0u) continue;
        const wr_ikc_chapter_status_t *s = &is[k++];
        if (s->source != WR_IKC_SRC_IKC || s->err != WR_OK) continue;
        atomic_store(&b->ch[i].size, s->text_raw_size + 1u);
        b->unsaved = true;
    }
    give(m, is);
    give(m, uid);
    return rc;
}

static bool on_entry(const wr_chapter_t *c, void *ctx)
{
    wr_chapter_t *out = (wr_chapter_t *)ctx;
    if (c->chapter_uid != out->chapter_uid) return true;
    *out = *c;
    return false;
}

static wr_err_t fetch_chapter(mod_weread_t *m, wk_book_t *b, uint32_t i)
{
    wk_chapter_t *c = &b->ch[i];
    const int32_t uid = (int32_t)c->uid;
    wr_ikc_resolved_t *at = &m->w.where;
    if (atomic_load(&c->size) != 0u) return WR_OK;
    wr_err_t rc = wr_ikb_resolve_chapter(m->client, &b->info, uid, at);
    if (rc == WR_ERR_ARCHIVE) { /* damaged: once more from what came over the net */
        rc = wr_raw_chapter_unpack_to_ikc(m->client, &b->info, uid);
        if (rc == WR_OK) rc = wr_ikb_resolve_chapter(m->client, &b->info, uid, at);
        else {
            rc = WR_OK;
            at->source = WR_IKC_MISSING;
        }
    }
    if (rc == WR_OK && at->source != WR_IKC_SRC_IKC && at->source != WR_IKC_MISSING) {
        rc = wr_ikb_materialize_chapter(m->client, &b->info, uid, at);
    }
    if (rc == WR_OK && at->source == WR_IKC_MISSING) {
        memset(&m->w.chapter, 0, sizeof(m->w.chapter));
        m->w.chapter.chapter_uid = uid;
        (void)wr_store_load_catalog(m->client, &b->info, on_entry, &m->w.chapter);
        bool tried = false;
        do rc = wr_raw_chapter_save(m->client, &b->info, &m->w.chapter); while (renewed(m, rc, "/book/chapterdownload", &tried));
        rc = heard(m, rc);
        if (rc == WR_OK) rc = wr_raw_chapter_unpack_to_ikc(m->client, &b->info, uid);
        if (rc == WR_OK) rc = wr_ikb_resolve_chapter(m->client, &b->info, uid, at);
    }
    if (rc == WR_OK && at->source != WR_IKC_SRC_IKC) rc = WR_ERR_STORAGE;
    const bool was = c->failed;
    c->failed = rc != WR_OK && rc != WR_ERR_HTTP && rc != WR_ERR_ABORTED;
    if (rc == WR_OK) {
        atomic_store_explicit(&c->size, at->text_raw_size + 1u, memory_order_release);
        b->unsaved = true;
    }
    lock(m);
    if (m->book == b) {
        if (rc == WR_OK) ++m->state.ready;
        if (c->failed != was) m->state.failed += c->failed ? 1u : UINT32_MAX;
        if (rc != WR_OK) m->state.err = error_of(rc);
        m->news = true;
    }
    unlock(m);
    return rc;
}

static bool tell(mod_weread_t *m);

/* Where the account was last, for a book that has not been read here. */
static void find_place(mod_weread_t *m, wk_book_t *b)
{
    const wr_book_t *info = &b->info;
    uint32_t i = 0u, at = 0u;
    while (i < b->count && (int32_t)b->ch[i].uid != info->progress_chapter_uid) ++i;
    if (i == b->count || info->progress_percent <= 0) return;
    b->chapter = i;
    if (info->progress_chapter_offset <= 0 || fetch_chapter(m, b, i) != WR_OK) return;
    if (wr_ikb_chapter_utf16_to_utf8(m->client, info, info->progress_chapter_uid, info->progress_chapter_offset, &at) == WR_OK) {
        b->offset = at;
    }
}

static bool is_plain(const char *s)
{
    while (*s != '\0' && (uint8_t)*s < 0x80u) ++s;
    return *s == '\0';
}

static uint32_t listed(const wk_book_t *b) { return b->info.chapter_size > 0 ? (uint32_t)b->info.chapter_size : 0u; }

/* New chapters are welcome, but nobody waits for them: they are there the next time
 * the book is opened. Once for each number the shelf gives, which may count others. */
static void more_chapters(mod_weread_t *m, wk_book_t *b)
{
    const wr_err_t rc = fetch_catalog(m, &b->info);
    if (rc == WR_OK) {
        b->contents = listed(b);
        b->unsaved = true;
    }
    lock(m);
    if (rc == WR_OK || !m->yield) m->late = false;
    unlock(m);
}

/* So that the one who waits can be told why it takes long. */
static wr_err_t first_catalog(mod_weread_t *m, const wr_book_t *info)
{
    lock(m);
    m->state.flags |= (uint32_t)CART_WEREAD_CONTENTS;
    m->news = true;
    unlock(m);
    (void)tell(m);
    const wr_err_t rc = fetch_catalog(m, info);
    lock(m);
    m->state.flags &= ~(uint32_t)CART_WEREAD_CONTENTS;
    m->news = true;
    unlock(m);
    return rc;
}

static cart_err_t prepare(mod_weread_t *m, wk_book_t *b, const char *id)
{
    find_t f = {.id = id, .out = &b->info};
    wr_err_t rc = wr_store_load_shelf(m->client, on_find, &f);
    if (!f.found) return rc == WR_ERR_NOT_LOGGED_IN ? CART_ERR_DENIED : CART_ERR_NOT_FOUND;
    if (b->info.format != WR_FORMAT_EPUB && b->info.format != WR_FORMAT_TXT) return CART_ERR_VERSION;
    b->txt = b->info.format == WR_FORMAT_TXT;
    b->english = is_plain(b->info.title) && b->info.title[0] != '\0';
    memcpy(b->id, id, strlen(id));
    size_t n = append(b->name, 0u, sizeof(b->name), "weread:");
    n = append(b->name, n, sizeof(b->name), id);
    n = append(b->name, n, sizeof(b->name), ":");
    (void)append_number(b->name, n, sizeof(b->name), b->info.version > 0 ? (uint32_t)b->info.version : 0u);
    if (!find_dir(m, b)) return CART_ERR_DENIED;
    rc = read_catalog(m, b);
    if (rc == WR_ERR_NOMEM) return CART_ERR_NOMEM;
    const bool first = rc != WR_OK;
    if (first) rc = first_catalog(m, &b->info);
    if (first && rc == WR_OK) rc = read_catalog(m, b);
    if (rc == WR_OK) rc = look_up_chapters(m, b);
    if (first && rc == WR_OK) {
        b->contents = listed(b);
        b->unsaved = true;
    }
    return error_of(rc);
}

static cart_err_t open_book(mod_weread_t *m, const char *id, uint32_t *chapters)
{
    wk_book_t *b = (wk_book_t *)get(m, sizeof(*b));
    if (!b) return CART_ERR_NOMEM;
    memset(b, 0, sizeof(*b));
    atomic_init(&b->users, 1u);
    atomic_init(&b->rev, 1u);
    b->m = m;
    const cart_err_t err = prepare(m, b, id);
    if (err != CART_OK) {
        book_drop(b);
        return err;
    }
    uint32_t ready = 0u;
    for (uint32_t i = 0u; i < b->count; ++i) ready += atomic_load(&b->ch[i].size) != 0u ? 1u : 0u;
    wk_notes_clear(&m->notes);
    m->asked = 0u;
    *chapters = b->count;
    lock(m);
    wk_book_t *old = m->book;
    m->book = NULL;
    memset(m->wanted, 0, sizeof(m->wanted));
    memset(m->marked, 0, sizeof(m->marked));
    m->download = m->late = false;
    m->state.flags &= ~(uint32_t)CART_WEREAD_DOWNLOADING;
    unlock(m);
    if (old && old->unsaved) wk_ready_save(old, &m->sys, &m->cfg);
    book_drop(old);
    find_place(m, b); /* may fetch a chapter: counted here */
    if (b->chapter < b->count && ready < b->count) {
        ready = 0u;
        for (uint32_t i = 0u; i < b->count; ++i) ready += atomic_load(&b->ch[i].size) != 0u ? 1u : 0u;
    }
    lock(m);
    m->book = b;
    m->state.chapters = b->count;
    m->state.ready = ready;
    m->state.failed = 0u;
    m->state.err = CART_OK;
    m->late = b->count < listed(b) && b->contents != listed(b);
    m->news = true;
    unlock(m);
    return CART_OK;
}

/* For the worker: the book cannot go while it works on it. */
static wk_book_t *current(mod_weread_t *m)
{
    lock(m);
    wk_book_t *b = m->book;
    if (b) atomic_fetch_add_explicit(&b->users, 1u, memory_order_relaxed);
    unlock(m);
    return b;
}

static void download_next(mod_weread_t *m, wk_book_t *b)
{
    wr_err_t rc = WR_OK;
    while (m->asked < b->count && (atomic_load(&b->ch[m->asked].size) != 0u || b->ch[m->asked].failed)) ++m->asked;
    if (m->asked < b->count) rc = fetch_chapter(m, b, m->asked);
    const bool lost = rc == WR_ERR_HTTP || rc == WR_ERR_AUTH_EXPIRED || rc == WR_ERR_NOT_LOGGED_IN || rc == WR_ERR_STORAGE;
    if (m->asked < b->count && !lost) return;
    lock(m);
    m->download = false;
    m->state.flags &= ~(uint32_t)CART_WEREAD_DOWNLOADING;
    m->news = true;
    unlock(m);
}

/* ---- What others say ---- */

typedef struct {
    void       *owner;
    const char *text;
    uint32_t    size, crc;
} text_t;

static void *ikb_get(void *ctx, size_t n) { return get((mod_weread_t *)ctx, n); }
static void ikb_give(void *ctx, void *p) { give((mod_weread_t *)ctx, p); }

static wr_err_t read_text(mod_weread_t *m, const wk_book_t *b, uint32_t i, text_t *out)
{
    const ikb_alloc_t alloc = {.alloc = ikb_get, .free = ikb_give, .ctx = m};
    *out = (text_t){0};
    wr_err_t rc = wr_ikb_open_stdio_chapter(m->client, &b->info, (int32_t)b->ch[i].uid, NULL, &m->w.file);
    if (rc != WR_OK) return rc;
    ikc_chapter_view_t view;
    const ikb_err_t err = ikc_load_meta_and_text(&m->w.file.reader, &alloc, &alloc, &out->owner, &view);
    wr_ikb_close_stdio_chapter(&m->w.file);
    if (err != IKB_OK) return err == IKB_ERR_NOMEM ? WR_ERR_NOMEM : WR_ERR_ARCHIVE;
    out->text = view.text;
    out->size = view.text_size;
    out->crc = ikb_crc32(view.text, view.text_size);
    return WR_OK;
}

static bool publish(mod_weread_t *m, wk_book_t *b, const wk_notes_t *n)
{
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < n->ranges; ++i) count += n->range[i].place != 0u && n->range[i].length != 0u ? 1u : 0u;
    wk_marks_t *k = (wk_marks_t *)get(m, sizeof(*k) + count * sizeof(k->mark[0]));
    if (!k) return false;
    atomic_init(&k->users, 1u);
    k->count = 0u;
    for (uint32_t i = 0u; i < n->ranges; ++i) {
        const wk_range_t *r = &n->range[i];
        if (r->place == 0u || r->length == 0u) continue;
        k->mark[k->count++] = (cart_book_mark_t){.offset = r->from, .length = r->length, .handle = WK_MARK(n->chapter, i)};
    }
    lock(m);
    uint32_t at = 0u;
    while (at < WK_KEPT && b->kept[at].chapter != n->chapter + 1u) ++at;
    if (at == WK_KEPT) {
        at = b->next;
        b->next = (b->next + 1u) % WK_KEPT;
        if (b->kept[at].chapter != 0u) b->ch[b->kept[at].chapter - 1u].notes = WK_UNASKED;
    }
    wk_marks_t *old = b->kept[at].marks;
    const bool same = old && old->count == count && b->kept[at].crc == n->crc && b->kept[at].size == n->size &&
                      memcmp(old->mark, k->mark, count * sizeof(k->mark[0])) == 0;
    const bool told = old || count != 0u;
    b->kept[at].chapter = n->chapter + 1u;
    b->kept[at].size = n->size;
    b->kept[at].crc = n->crc;
    b->kept[at].marks = k;
    if (!same && told) {
        atomic_fetch_add(&b->rev, 1u);
        uint32_t i = 0u;
        while (i < WANTED && m->marked[i] != 0u && m->marked[i] != n->chapter + 1u) ++i;
        m->marked[i < WANTED ? i : 0u] = n->chapter + 1u;
    }
    unlock(m);
    marks_drop(m, old);
    return true;
}

typedef struct {
    mod_weread_t *m;
    wr_underline_t *u;
    uint32_t      count, cap;
    bool          full;
} underlines_t;

static bool on_underline(const wr_underline_t *u, void *ctx)
{
    underlines_t *k = (underlines_t *)ctx;
    void *p = k->u;
    if (u->people <= 0 || u->start < 0 || u->end <= u->start || k->count == WK_MARKS_MAX) return true;
    if (!wk_grow(&k->m->sys, &p, &k->cap, k->count + 1u, sizeof(*k->u))) {
        k->full = true;
        return false;
    }
    k->u = (wr_underline_t *)p;
    k->u[k->count++] = *u;
    return true;
}

/* Where the ranges are in this text. What has been compared before stays. */
static wr_err_t place_ranges(mod_weread_t *m, const wk_book_t *b, wk_notes_t *n, const text_t *t, bool all)
{
    wr_range_t *r = (wr_range_t *)get(m, (n->ranges + 1u) * sizeof(*r));
    if (!r) return WR_ERR_NOMEM;
    for (uint32_t i = 0u; i < n->ranges; ++i) r[i] = (wr_range_t){.start = n->range[i].start, .end = n->range[i].end};
    const wr_err_t rc = wr_ikb_chapter_ranges(m->client, &b->info, (int32_t)b->ch[n->chapter].uid, r, n->ranges);
    for (uint32_t i = 0u; rc == WR_OK && i < n->ranges; ++i) {
        wk_range_t *to = &n->range[i];
        if (to->place == 2u && !all) continue;
        const bool there = r[i].from < r[i].to && r[i].to <= t->size;
        to->place = there ? 1u : 0u;
        to->from = there ? r[i].from : 0u;
        to->length = there ? r[i].to - r[i].from : 0u;
    }
    give(m, r);
    n->size = t->size;
    n->crc = t->crc;
    return rc;
}

static wr_err_t ask_underlines(mod_weread_t *m, const wk_book_t *b, wk_notes_t *n)
{
    underlines_t k = {.m = m};
    bool tried = false;
    wr_err_t rc;
    do {
        k.count = 0u;
        rc = wr_chapter_get_underlines(m->client, b->id, (int32_t)b->ch[n->chapter].uid, on_underline, &k);
    } while (renewed(m, rc, "/book/underlines", &tried));
    rc = heard(m, k.full ? WR_ERR_NOMEM : rc);
    wk_range_t *fresh = rc == WR_OK ? (wk_range_t *)get(m, (k.count + 1u) * sizeof(*fresh)) : NULL;
    if (rc == WR_OK && !fresh) rc = WR_ERR_NOMEM;
    for (uint32_t i = 0u; rc == WR_OK && i < k.count; ++i) {
        fresh[i] = (wk_range_t){.start = k.u[i].start, .end = k.u[i].end};
        for (uint32_t j = 0u; j < n->ranges; ++j) {
            if (n->range[j].start != k.u[i].start || n->range[j].end != k.u[i].end) continue;
            fresh[i] = n->range[j];
            n->range[j].start = -1; /* still there */
            break;
        }
        fresh[i].people = (uint32_t)k.u[i].people;
    }
    if (rc == WR_OK) {
        for (uint32_t j = 0u; j < n->ranges; ++j) {
            if (n->range[j].start >= 0 && n->range[j].fetched != 0u) wk_notes_drop(n, &n->range[j], n->len);
        }
        give(m, n->range);
        n->range = fresh;
        n->ranges = k.count;
        n->range_cap = k.count + 1u;
        n->fetched = now_s(m);
    }
    give(m, k.u);
    return rc;
}

/* What is kept first, then what the server says now. False without a connection. */
static bool ask_notes(mod_weread_t *m, wk_book_t *b, uint32_t chapter)
{
    wk_notes_t *n = &m->notes;
    text_t t;
    wr_err_t rc = read_text(m, b, chapter, &t);
    bool any = rc == WR_OK && wk_notes_load(n, &m->cfg, b, chapter) == CART_OK;
    if (any && (n->size != t.size || n->crc != t.crc)) {
        rc = place_ranges(m, b, n, &t, true);
        if (rc == WR_OK) (void)wk_notes_save(n, &m->cfg);
        else any = false;
    }
    if (any) any = publish(m, b, n);
    if (rc == WR_OK && !is_fresh(m, n->fetched)) {
        rc = ask_underlines(m, b, n);
        if (rc == WR_OK) rc = place_ranges(m, b, n, &t, false);
        if (rc == WR_OK) {
            (void)wk_notes_save(n, &m->cfg); /* or it is asked for again next time */
            any = publish(m, b, n);
        }
    }
    if (rc != WR_OK) wk_notes_clear(n); /* half done */
    give(m, t.owner);
    lock(m);
    b->ch[chapter].notes = any ? WK_LOADED : WK_FAILED;
    unlock(m);
    return error_of(rc) != CART_ERR_IO;
}

/* Somebody was in a hurry: once more after that, if the book is still the same. */
static void want_again(mod_weread_t *m, const wk_book_t *b, uint32_t chapter)
{
    uint32_t i = 0u;
    lock(m);
    while (i < WANTED && m->wanted[i] != 0u && m->wanted[i] != chapter + 1u) ++i;
    if (m->yield && m->book == b && i < WANTED) m->wanted[i] = chapter + 1u;
    unlock(m);
}

typedef struct {
    wk_notes_t *n;
    wk_record_t of;   /* kind, and what they belong to */
    char        quote[256];
    uint16_t    quote_len;
    bool        full;
} taking_t;

static bool on_thought(const wr_thought_t *t, void *ctx)
{
    taking_t *k = (taking_t *)ctx;
    wk_record_t r = k->of;
    const uint16_t id = cut_text(t->id, sizeof(t->id) - 1u);
    if (id == 0u) return true;
    if (r.type == 3u) {
        r.id = t->id;
        r.id_len = id;
        r.quote = t->quote;
        r.quote_len = cut_text(t->quote, 4096u);
        r.total = t->replies > 0 ? (uint32_t)t->replies : 0u;
        /* Some are about a little more or less than what is underlined. */
        if (k->quote_len == 0u && t->start == r.start && t->end == r.end) {
            k->quote_len = cut_text(t->quote, sizeof(k->quote) - 1u);
            memcpy(k->quote, t->quote, k->quote_len);
        }
    } else {
        r.reply = t->id;
        r.reply_len = id;
        r.to = t->reply_to;
        r.to_len = cut_text(t->reply_to, 128u);
    }
    r.author = t->author;
    r.author_len = cut_text(t->author, 128u);
    r.text = t->text;
    r.text_len = cut_text(t->text, 16384u);
    r.likes = t->likes > 0 ? (uint32_t)t->likes : 0u;
    r.created = t->created > 0 ? (uint64_t)t->created : 0u;
    k->full = !wk_notes_add(k->n, &r);
    return !k->full;
}

/* The k-th thought about this range. */
static bool find_thought(const wk_notes_t *n, const wk_range_t *about, uint32_t k, wk_record_t *out)
{
    for (uint32_t at = 0u; wk_notes_next(n, &at, out);) {
        if (out->type == 3u && out->start == about->start && out->end == about->end && k-- == 0u) return true;
    }
    return false;
}

static bool is_wanted(const wk_record_t *r, const wk_range_t *about, const wk_record_t *under)
{
    if (!under) return r->type == 3u && r->start == about->start && r->end == about->end;
    return r->type == 4u && r->id_len == under->id_len && memcmp(r->id, under->id, r->id_len) == 0;
}

static uint32_t count_wanted(const wk_notes_t *n, const wk_range_t *about, const wk_record_t *under)
{
    wk_record_t r;
    uint32_t count = 0u;
    for (uint32_t at = 0u; wk_notes_next(n, &at, &r);) count += is_wanted(&r, about, under) ? 1u : 0u;
    return count;
}

/* One more page about the range, or the first again. */
static wr_err_t ask_thoughts(mod_weread_t *m, const wk_book_t *b, wk_range_t *about, bool again)
{
    wk_notes_t *n = &m->notes;
    taking_t k = {.n = n, .of = {.type = 3u, .start = about->start, .end = about->end}};
    wr_thought_page_t page = {0};
    wr_err_t rc;
    bool tried = false;
    wk_notes_trim(n, about);
    const uint32_t before = n->len;
    if (!again) page = (wr_thought_page_t){.next = (int32_t)about->next, .synckey = (int64_t)about->sync};
    do {
        n->len = before;
        rc = wr_range_get_thoughts(m->client, b->id, (int32_t)b->ch[n->chapter].uid, about->start, about->end,
                                   WR_MAX_THOUGHTS, &page, on_thought, &k);
    } while (renewed(m, rc, "/book/readreviews", &tried));
    rc = heard(m, k.full ? WR_ERR_NOMEM : rc);
    if (rc != WR_OK) {
        n->len = before;
        return rc;
    }
    if (again) wk_notes_drop(n, about, before);
    about->fetched = now_s(m);
    about->next = page.more && page.next > 0 ? (uint32_t)page.next : 0u;
    about->sync = page.synckey > 0 ? (uint64_t)page.synckey : 0u;
    about->total = page.total > 0 ? (uint32_t)page.total : count_wanted(n, about, NULL);
    text_t t;
    if (k.quote_len != 0u && about->place != 2u && read_text(m, b, n->chapter, &t) == WR_OK) {
        if (t.size == n->size && t.crc == n->crc) (void)wk_range_check(about, t.text, t.size, k.quote, k.quote_len);
        give(m, t.owner);
    }
    return WR_OK;
}

static wr_err_t ask_replies(mod_weread_t *m, const wk_range_t *about, uint32_t which, bool again)
{
    wk_notes_t *n = &m->notes;
    wk_record_t r;
    char id[WR_MAX_REVIEW_ID_LEN];
    if (!find_thought(n, about, which, &r) || r.id_len >= sizeof(id)) return WR_ERR_INVALID_ARG;
    memcpy(id, r.id, r.id_len);
    id[r.id_len] = '\0';
    taking_t k = {.n = n, .of = {.type = 4u, .id = id, .id_len = r.id_len}};
    wr_thought_page_t page = {.next = again ? 0 : (int32_t)r.next};
    wr_err_t rc;
    bool tried = false;
    const uint32_t before = n->len;
    do {
        n->len = before;
        rc = wr_thought_get_replies(m->client, id, WR_MAX_THOUGHTS, &page, on_thought, &k);
    } while (renewed(m, rc, "/review/single", &tried));
    rc = heard(m, k.full ? WR_ERR_NOMEM : rc);
    if (rc != WR_OK) {
        n->len = before;
        return rc;
    }
    if (again) wk_notes_drop_replies(n, id, r.id_len, before);
    if (!find_thought(n, about, which, &r)) return WR_ERR_INVALID_ARG;
    r.fetched = now_s(m);
    r.next = page.more && page.next > 0 ? (uint32_t)page.next : 0u;
    if (page.total > 0) r.total = (uint32_t)page.total;
    return wk_notes_replace(n, r.at, &r) ? WR_OK : WR_ERR_NOMEM;
}

static uint16_t cut_words(const wk_record_t *r)
{
    size_t n = r->text_len;
    if (n <= CART_WEREAD_WORDS_MAX) return (uint16_t)n;
    n = CART_WEREAD_WORDS_MAX;
    while (((uint8_t)r->text[n] & 0xC0u) == 0x80u) --n;
    return (uint16_t)n;
}

static cart_err_t hand_over(mod_weread_t *m, uint32_t app_gen, const wk_range_t *about, const wk_record_t *under,
                            uint32_t from, cart_weread_page_t *page, result_t **out)
{
    const wk_notes_t *n = &m->notes;
    wk_record_t r;
    size_t bytes = 0u;
    uint32_t i = 0u;
    for (uint32_t at = 0u; wk_notes_next(n, &at, &r);) {
        if (!is_wanted(&r, about, under)) continue;
        if (i >= from && i - from < CART_WEREAD_PAGE) {
            bytes += CART_WEREAD_THOUGHT_HEAD + (size_t)r.author_len + r.to_len + cut_words(&r);
            ++page->count;
        }
        ++i;
    }
    const bool more = i > from + page->count || (under ? under->next : about->next) != 0u;
    const uint32_t total = under ? under->total : about->total;
    page->total = total > i || more ? total : i;
    page->next = more && page->count != 0u ? from + page->count : 0u;
    const cart_err_t err = result_new(m, app_gen, bytes, out);
    if (err != CART_OK) return err;
    cart_wr_t w = cart_wr_init((*out)->data, bytes);
    i = 0u;
    for (uint32_t at = 0u; wk_notes_next(n, &at, &r);) {
        if (!is_wanted(&r, about, under)) continue;
        const uint32_t k = i++;
        if (k < from || k - from >= CART_WEREAD_PAGE) continue;
        const cart_weread_thought_t t = {
            .likes = r.likes, .replies = r.type == 3u ? r.total : 0u, .created = r.created > UINT32_MAX ? 0u : (uint32_t)r.created,
            .author_len = r.author_len, .to_len = r.to_len, .text_len = cut_words(&r)
        };
        cart_weread_thought_encode(&w, &t);
        cart_wr_bytes(&w, r.author, t.author_len);
        cart_wr_bytes(&w, r.to, t.to_len);
        cart_wr_bytes(&w, r.text, t.text_len);
    }
    (*out)->blob = (cart_blob_desc_t){.data = (*out)->data, .len = (uint32_t)w.len};
    return CART_OK;
}

static cart_err_t say(mod_weread_t *m, const job_t *j, wk_book_t *b, cart_weread_page_t *page, result_t **out)
{
    wk_notes_t *n = &m->notes;
    const uint32_t chapter = j->a >> WK_MARK_BITS, place = (j->a & ((1u << WK_MARK_BITS) - 1u)) - 1u;
    const bool replies = j->op == CART_WEREAD_OP_REPLIES;
    const uint32_t from = replies ? j->c : j->b;
    wk_record_t of;
    if (chapter >= b->count || from > UINT32_MAX - CART_WEREAD_PAGE) return CART_ERR_NOT_FOUND;
    cart_err_t err = wk_notes_load(n, &m->cfg, b, chapter);
    if (err != CART_OK || place >= n->ranges) return CART_ERR_NOT_FOUND;
    wk_range_t *about = &n->range[place];
    const wk_range_t was = *about;
    if (replies && !find_thought(n, about, j->b, &of)) return CART_ERR_NOT_FOUND;
    const uint32_t have = count_wanted(n, about, replies ? &of : NULL);
    const bool again = from == 0u && !is_fresh(m, replies ? of.fetched : about->fetched);
    const bool more = have < from + CART_WEREAD_PAGE && (replies ? of.next : about->next) != 0u;
    if (again || more) {
        const wr_err_t rc = replies ? ask_replies(m, about, j->b, again) : ask_thoughts(m, b, about, again);
        if (rc == WR_OK) (void)wk_notes_save(n, &m->cfg);
        else if (have <= from) return error_of(rc); /* else what is kept will do */
        if (rc == WR_OK && (was.from != about->from || was.length != about->length || (was.place != 0u) != (about->place != 0u))) {
            (void)publish(m, b, n);
        }
    }
    if (replies && !find_thought(n, about, j->b, &of)) return CART_ERR_NOT_FOUND;
    return hand_over(m, j->app_gen, about, replies ? &of : NULL, from, page, out);
}

/* ---- For the reader ---- */

static cart_err_t books_open(void *ctx, uint32_t app_gen, const char *name, size_t len, cart_book_t *info, void **book)
{
    mod_weread_t *m = (mod_weread_t *)ctx;
    cart_err_t err = CART_OK;
    lock(m);
    wk_book_t *b = m->book;
    if (app_gen != m->account.app_gen) err = CART_ERR_DENIED;
    else if (!b || strlen(b->id) != len || memcmp(b->id, name, len) != 0) err = CART_ERR_NOT_FOUND;
    else atomic_fetch_add_explicit(&b->users, 1u, memory_order_relaxed);
    unlock(m);
    if (err != CART_OK) return err;
    *info = (cart_book_t){.chapters = b->count, .english = b->english, .chapter = b->chapter, .offset = b->offset};
    memcpy(info->id, b->name, sizeof(info->id));
    size_t n = strnlen(b->info.title, sizeof(info->title) - 1u);
    while (n > 0u && ((uint8_t)b->info.title[n] & 0xC0u) == 0x80u) --n;
    memcpy(info->title, b->info.title, n);
    atomic_fetch_add(&m->alive, 1u);
    *book = b;
    return CART_OK;
}

static void books_close(void *ctx, void *book)
{
    mod_weread_t *m = (mod_weread_t *)ctx;
    book_drop((wk_book_t *)book);
    atomic_fetch_sub(&m->alive, 1u);
}

static void books_chapter(void *ctx, void *book, uint32_t i, cart_book_chapter_t *out)
{
    (void)ctx;
    const wk_book_t *b = (const wk_book_t *)book;
    const wk_chapter_t *c = &b->ch[i];
    const uint32_t size = atomic_load_explicit(&c->size, memory_order_acquire);
    *out = (cart_book_chapter_t){.uid = c->uid, .size = size != 0u ? size - 1u : c->words * 3u, .level = c->level, .there = size != 0u};
    copy_text(out->title, sizeof(out->title), b->titles + c->title);
}

static cart_err_t books_part(void *ctx, void *book, uint32_t i, cart_book_part_t *out)
{
    mod_weread_t *m = (mod_weread_t *)ctx;
    wk_book_t *b = (wk_book_t *)book;
    uint32_t there = atomic_load_explicit(&b->ch[i].size, memory_order_acquire);
    if (there == 0u) return CART_ERR_NOT_FOUND;
    const size_t len = wk_chapter_path(b, i, "ikc", out->path);
    uint64_t size = 0u;
    if (!wk_ready_check(&m->cfg, out->path, len, b->ch[i].uid, &size)) { /* FETCH looks closer */
        lock(m);
        if (atomic_compare_exchange_strong(&b->ch[i].size, &there, 0u) && m->book == b) --m->state.ready;
        unlock(m);
        return CART_ERR_NOT_FOUND;
    }
    out->offset = 0u;
    out->size = (uint32_t)size;
    return CART_OK;
}

static uint32_t books_marks(void *ctx, void *book, uint32_t i, uint32_t size, uint32_t crc, cart_book_mark_t *out, uint32_t cap)
{
    mod_weread_t *m = (mod_weread_t *)ctx;
    wk_book_t *b = (wk_book_t *)book;
    wk_marks_t *k = NULL;
    bool ask = false;
    lock(m);
    for (uint32_t at = 0u; at < WK_KEPT && !m->hidden; ++at) {
        if (b->kept[at].chapter == i + 1u && b->kept[at].size == size && b->kept[at].crc == crc) k = b->kept[at].marks;
    }
    if (k) {
        atomic_fetch_add_explicit(&k->users, 1u, memory_order_relaxed);
    } else if (!m->hidden && m->book == b && b->ch[i].notes == WK_UNASKED) {
        memmove(&m->wanted[1], &m->wanted[0], sizeof(m->wanted) - sizeof(m->wanted[0]));
        m->wanted[0] = i + 1u; /* the latest first; one that falls out is asked for when it is shown again */
        ask = true;
    }
    unlock(m);
    if (ask) cart_notify(&m->cfg.notify);
    if (!k) return 0u;
    const uint32_t n = k->count;
    if (n <= cap && n != 0u) memcpy(out, k->mark, n * sizeof(*out));
    marks_drop(m, k);
    return n;
}

static uint32_t books_rev(void *ctx, void *book)
{
    (void)ctx;
    return atomic_load(&((wk_book_t *)book)->rev);
}

cart_book_api_t mod_weread_books(mod_weread_t *m)
{
    return (cart_book_api_t){m, books_open, books_close, books_chapter, books_part, books_marks, books_rev};
}

/* ---- The service, main thread ---- */

static void come_in(mod_weread_t *m, cart_host_t *host, cart_mem_account_t account)
{
    lock(m);
    const bool first = !m->started;
    m->started = true;
    m->host = host;
    m->account = account;
    unlock(m);
    if (first) cart_notify(&m->cfg.notify);
}

static cart_err_t list(mod_weread_t *m, const uint8_t *req, size_t req_len, cart_wr_t *w)
{
    uint32_t offset;
    uint16_t limit, count = 0u;
    if (!cart_weread_list_decode(req, req_len, &offset, &limit)) return CART_ERR_INVALID;
    lock(m);
    shelf_t *s = m->shelf;
    if (s) atomic_fetch_add_explicit(&s->users, 1u, memory_order_relaxed);
    unlock(m);
    cart_wr_zero(w, CART_WEREAD_HEAD_SIZE);
    cart_err_t err = w->bad ? CART_ERR_OVERFLOW : CART_OK;
    while (s && err == CART_OK && count < limit && offset < s->count) {
        const entry_t *e = &s->entry[offset++];
        cart_weread_item_t i = {.flags = e->flags, .percent = e->percent, .id = s->text + e->id, .title = s->text + e->title, .author = s->text + e->author};
        i.id_len = (uint8_t)strlen(i.id);
        i.title_len = (uint8_t)strlen(i.title);
        i.author_len = (uint8_t)strlen(i.author);
        const size_t before = w->len;
        cart_weread_item_encode(w, &i);
        if (w->bad) {
            w->bad = false;
            w->len = before;
            if (count == 0u) err = CART_ERR_OVERFLOW;
            break;
        }
        ++count;
    }
    if (err == CART_OK) {
        w->buf[0] = (uint8_t)count;
        w->buf[1] = (uint8_t)(count >> 8);
    }
    shelf_drop(m, s);
    return err;
}

static bool one_number(const uint8_t *req, size_t len, uint32_t *out)
{
    cart_rd_t r = cart_rd_init(req, len);
    *out = cart_rd_u32(&r);
    return cart_rd_done(&r);
}

static cart_err_t set_shown(mod_weread_t *m, bool on)
{
    lock(m);
    m->hidden = !on;
    m->chosen = true;
    const uint32_t flag = (uint32_t)CART_WEREAD_THOUGHTS;
    m->state.flags = on ? m->state.flags | flag : m->state.flags & ~flag;
    wk_book_t *b = m->book;
    if (b) atomic_fetch_add(&b->rev, 1u);
    for (uint32_t i = 0u; b && on && i < b->count; ++i) { /* another try */
        if (b->ch[i].notes == WK_FAILED) b->ch[i].notes = WK_UNASKED;
    }
    unlock(m);
    cart_notify(&m->cfg.notify);
    return CART_OK;
}

static cart_err_t call_sync(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                            const uint8_t *req, size_t len, uint8_t *resp, size_t *resp_len)
{
    mod_weread_t *m = (mod_weread_t *)ctx;
    cart_wr_t w = cart_wr_init(resp, resp && resp_len ? *resp_len : 0u);
    uint32_t on = 0u;
    cart_err_t err = CART_OK;
    come_in(m, host, account);
    switch (op) {
    case CART_WEREAD_OP_GET_STATE: {
        if (len != 0u) return CART_ERR_INVALID;
        lock(m);
        const cart_weread_state_t s = m->state;
        unlock(m);
        cart_weread_state_encode(&w, &s);
        if (w.bad) return CART_ERR_OVERFLOW;
        break;
    }
    case CART_WEREAD_OP_CANCEL_LOGIN:
        if (len != 0u) return CART_ERR_INVALID;
        lock(m);
        if (m->polling) cancel(m, true);
        m->polling = false;
        if (m->state.login != CART_WEREAD_STARTING) m->state.login = m->in ? CART_WEREAD_IN : CART_WEREAD_OUT;
        unlock(m);
        break;
    case CART_WEREAD_OP_LIST: err = list(m, req, len, &w); break;
    case CART_WEREAD_OP_DOWNLOAD:
        if (!one_number(req, len, &on) || on > 1u) return CART_ERR_INVALID;
        lock(m);
        if (!m->book) err = CART_ERR_NOT_FOUND;
        m->download = err == CART_OK && on != 0u;
        if (m->download) m->state.flags |= (uint32_t)CART_WEREAD_DOWNLOADING;
        else m->state.flags &= ~(uint32_t)CART_WEREAD_DOWNLOADING;
        unlock(m);
        cart_notify(&m->cfg.notify);
        break;
    case CART_WEREAD_OP_SHOW_THOUGHTS:
        if (!one_number(req, len, &on) || on > 1u) return CART_ERR_INVALID;
        err = set_shown(m, on != 0u);
        break;
    default: return CART_ERR_INVALID;
    }
    if (resp_len) *resp_len = err == CART_OK ? w.len : 0u;
    return err;
}

static bool read_job(job_t *j, const uint8_t *req, size_t len)
{
    cart_rd_t r = cart_rd_init(req, len);
    switch (j->op) {
    case CART_WEREAD_OP_LOGIN:
    case CART_WEREAD_OP_LOGOUT:
    case CART_WEREAD_OP_REFRESH:  return len == 0u;
    case CART_WEREAD_OP_OPEN:
        if (len == 0u || len > CART_WEREAD_ID_MAX || !cart_utf8_valid(req, len)) return false;
        memcpy(j->id, req, len);
        return true;
    case CART_WEREAD_OP_FETCH:    j->a = cart_rd_u32(&r); break;
    case CART_WEREAD_OP_REPLIES:
    case CART_WEREAD_OP_THOUGHTS:
        j->a = cart_rd_u32(&r);
        j->b = cart_rd_u32(&r);
        if (j->op == CART_WEREAD_OP_REPLIES) j->c = cart_rd_u32(&r);
        if ((j->a & ((1u << WK_MARK_BITS) - 1u)) == 0u) return false;
        break;
    default: return false;
    }
    return cart_rd_done(&r);
}

static cart_err_t call_async(void *ctx, cart_host_t *host, cart_mem_account_t account, uint32_t req_id,
                             uint16_t op, const uint8_t *req, size_t len)
{
    mod_weread_t *m = (mod_weread_t *)ctx;
    job_t j = {.op = op, .req_id = req_id, .app_gen = account.app_gen};
    if (!read_job(&j, req, len)) return CART_ERR_INVALID;
    come_in(m, host, account);
    lock(m);
    const bool room = m->queued + (m->idling ? 1u : 0u) < JOBS; /* what idles comes back */
    if (room) m->job[m->queued++] = j;
    if (room && m->idling && op != CART_WEREAD_OP_REFRESH) interrupt(m);
    else if (room && m->polling) cancel(m, true); /* the long wait for the phone is not worth waiting for */
    unlock(m);
    if (!room) return CART_ERR_BUSY;
    cart_notify(&m->cfg.notify);
    return CART_OK;
}

static void unload(void *ctx, cart_host_t *host, uint32_t gen)
{
    (void)host;
    mod_weread_t *m = (mod_weread_t *)ctx;
    lock(m);
    if (m->account.app_gen == gen) {
        m->account.app_gen = 0u;
        m->queued = 0u; /* the host answers for these */
        m->download = m->late = m->yield = false;
        m->state.flags &= ~(uint32_t)CART_WEREAD_DOWNLOADING;
        if (m->state.login != CART_WEREAD_STARTING) m->state.login = m->in ? CART_WEREAD_IN : CART_WEREAD_OUT;
        m->polling = false;
        memset(m->wanted, 0, sizeof(m->wanted));
        cancel(m, true);
    }
    unlock(m);
}

cart_service_t mod_weread_service(mod_weread_t *m)
{
    return (cart_service_t){
        .name = CART_WEREAD_SERVICE, .version = CART_WEREAD_VERSION, .ctx = m, .memory = {.max_app_bytes = 256u * 1024u},
        .call_sync = call_sync, .call_async = call_async, .on_app_unload = unload
    };
}

/* ---- The worker ---- */

static void log_out(mod_weread_t *m)
{
    wr_client_logout_local(m->client);
    wk_notes_clear(&m->notes);
    lock(m);
    shelf_t *shelf = m->shelf;
    wk_book_t *book = m->book;
    m->shelf = NULL;
    m->book = NULL;
    m->state = (cart_weread_state_t){.login = CART_WEREAD_OUT, .flags = m->state.flags & (uint32_t)CART_WEREAD_THOUGHTS};
    m->download = m->polling = m->in = false;
    m->news = true;
    unlock(m);
    shelf_drop(m, shelf);
    book_drop(book);
}

/* Somebody else was in a hurry. */
static bool put_back(mod_weread_t *m, const job_t *j)
{
    lock(m);
    const bool again = m->yield && m->account.app_gen == j->app_gen && m->queued < JOBS;
    if (again) m->job[m->queued++] = *j;
    unlock(m);
    return again;
}

static void do_job(mod_weread_t *m, cart_host_t *host, const job_t *j)
{
    uint8_t payload[CART_WEREAD_PAGE_SIZE];
    cart_wr_t w = cart_wr_init(payload, sizeof(payload));
    result_t *r = NULL;
    uint32_t n = 0u;
    cart_weread_page_t page = {0};
    cart_err_t err = CART_OK;
    wk_book_t *b = NULL;
    switch (j->op) {
    case CART_WEREAD_OP_LOGIN:   err = login(m, j->app_gen, &r); break;
    case CART_WEREAD_OP_LOGOUT:  log_out(m); break;
    case CART_WEREAD_OP_REFRESH:
        err = error_of(refresh(m));
        if (err == CART_ERR_IO && put_back(m, j)) return;
        lock(m);
        n = m->state.books;
        unlock(m);
        cart_wr_u32(&w, n);
        break;
    case CART_WEREAD_OP_OPEN:
        err = open_book(m, j->id, &n);
        cart_wr_u32(&w, n);
        break;
    default:
        b = current(m);
        if (!b) err = CART_ERR_NOT_FOUND;
        else if (j->op == CART_WEREAD_OP_FETCH) err = j->a < b->count ? error_of(fetch_chapter(m, b, j->a)) : CART_ERR_INVALID;
        else {
            err = say(m, j, b, &page, &r);
            cart_weread_page_encode(&w, &page);
        }
        book_drop(b);
        break;
    }
    const cart_async_resource_t res = {
        .type_id = j->op == CART_WEREAD_OP_LOGIN ? CART_TYPE_SURFACE : CART_TYPE_BLOB,
        .ptr = r ? j->op == CART_WEREAD_OP_LOGIN ? (void *)&r->surface : (void *)&r->blob : NULL, .dtor = result_dtor, .dtor_ctx = r
    };
    (void)cart_complete_async(host, j->app_gen, j->req_id, err, payload, err == CART_OK ? w.len : 0u, r ? &res : NULL);
}

/* False if the host had no room. */
static bool post(mod_weread_t *m, cart_host_t *host, uint32_t gen, cart_weread_news_t what, uint32_t chapter)
{
    const cart_event_t ev = {
        .type = CART_EV_SERVICE, .source_svc_id = m->account.svc_id, .target_app_gen = gen,
        .coalesce_key = what == CART_WEREAD_NEWS_STATE ? 1u : 2u + chapter, .arg0 = (uint32_t)what, .arg1 = (int32_t)chapter
    };
    const cart_err_t err = cart_post_event(host, &ev);
    return err == CART_OK || err == CART_ERR_STALE;
}

static bool tell(mod_weread_t *m)
{
    uint32_t marked[WANTED];
    lock(m);
    cart_host_t *host = m->host;
    const uint32_t gen = m->account.app_gen;
    const bool state = m->news;
    memcpy(marked, m->marked, sizeof(marked));
    m->news = false;
    memset(m->marked, 0, sizeof(m->marked));
    unlock(m);
    if (!host || gen == 0u) return true;
    bool ok = !state || post(m, host, gen, CART_WEREAD_NEWS_STATE, 0u);
    if (!ok) news(m);
    for (uint32_t i = 0u; i < WANTED; ++i) {
        if (marked[i] == 0u || post(m, host, gen, CART_WEREAD_NEWS_MARKS, marked[i] - 1u)) continue;
        lock(m);
        if (m->marked[i] == 0u) m->marked[i] = marked[i];
        unlock(m);
        ok = false;
    }
    return ok;
}

uint32_t mod_weread_work(void *ctx)
{
    mod_weread_t *m = (mod_weread_t *)ctx;
    job_t j = {0};
    uint32_t chapter = 0u;
    lock(m);
    cart_host_t *host = m->host;
    bool go = m->started && !atomic_load(&m->stopped);
    if (go && m->client && m->queued != 0u) {
        uint32_t i = 0u; /* the shelf last */
        while (i < m->queued && m->job[i].op == CART_WEREAD_OP_REFRESH) ++i;
        if (i == m->queued) i = 0u;
        if (m->job[i].op != CART_WEREAD_OP_REFRESH || m->wanted[0] == 0u) {
            j = m->job[i];
            --m->queued;
            memmove(&m->job[i], &m->job[i + 1u], (m->queued - i) * sizeof(m->job[0]));
        }
    }
    if (go && m->client && j.op == 0u) {
        chapter = m->wanted[0];
        memmove(&m->wanted[0], &m->wanted[1], sizeof(m->wanted) - sizeof(m->wanted[0]));
        m->wanted[WANTED - 1u] = 0u;
        if (chapter != 0u && m->book) m->book->ch[chapter - 1u].notes = WK_WANTED;
    }
    const uint64_t now = m->sys.now_us(m->sys.ctx);
    const bool polling = m->polling && now >= m->poll_at, download = m->download, hidden = m->hidden, chosen = m->chosen && m->client;
    if (chosen) m->chosen = false;
    if (!m->book) m->late = false;
    const bool late = m->late && m->client && j.op == 0u && chapter == 0u && !polling && !download;
    m->idling = go && (late || (j.op == 0u && chapter != 0u) || j.op == CART_WEREAD_OP_REFRESH);
    m->yield = false;
    if (go) cancel(m, false);
    atomic_store(&m->busy, go);
    unlock(m);
    if (!go) return CART_WORK_IDLE;

    if (chosen && m->cfg.net->kv_set) (void)m->cfg.net->kv_set(m->cfg.net->ctx, HIDDEN, hidden ? "0" : "1");
    wk_book_t *b = chapter != 0u || download || late ? current(m) : NULL;
    if (!start(m)) {
        lock(m); /* nobody is left waiting */
        j = m->queued != 0u ? m->job[0] : j;
        if (m->queued != 0u) memmove(&m->job[0], &m->job[1], --m->queued * sizeof(m->job[0]));
        m->state.login = CART_WEREAD_FAILED;
        m->news = true;
        unlock(m);
        if (j.op != 0u) (void)cart_complete_async(host, j.app_gen, j.req_id, CART_ERR_NOMEM, NULL, 0u, NULL);
    } else if (j.op != 0u) {
        do_job(m, host, &j);
    } else if (chapter != 0u) {
        if (b && !ask_notes(m, b, chapter - 1u)) want_again(m, b, chapter - 1u);
    } else if (polling) {
        m->poll_at = now + POLL_US;
        poll_login(m);
    } else if (download && b) {
        download_next(m, b);
    } else if (late && b) {
        more_chapters(m, b);
    }
    book_drop(b);
    const bool told = tell(m);
    lock(m);
    m->idling = false;
    const bool on = !atomic_load(&m->stopped), more = on && (m->queued != 0u || m->wanted[0] != 0u || m->download || m->late);
    const bool poll = on && m->polling;
    unlock(m);
    if (!more && (b = current(m)) != NULL) {
        if (b->unsaved) wk_ready_save(b, &m->sys, &m->cfg);
        book_drop(b);
    }
    lock(m);
    const uint64_t then = m->sys.now_us(m->sys.ctx);
    atomic_store(&m->busy, false);
    unlock(m);
    if (more || (poll && then >= m->poll_at)) return CART_WORK_NOW;
    if (!told) return RETRY_US;
    return poll ? (uint32_t)(m->poll_at - then) : CART_WORK_IDLE;
}

bool mod_weread_busy(mod_weread_t *m)
{
    lock(m);
    const bool waits = m->queued != 0u || m->wanted[0] != 0u || m->polling || m->download || m->late || m->chosen || m->news ||
                       (m->started && !m->client && m->state.login == CART_WEREAD_STARTING);
    unlock(m);
    return waits || atomic_load(&m->busy);
}

void mod_weread_stop(mod_weread_t *m)
{
    lock(m);
    atomic_store(&m->stopped, true);
    cancel(m, true);
    unlock(m);
}

cart_err_t mod_weread_create(const mod_weread_cfg_t *cfg, mod_weread_t **out)
{
    if (!cfg || !out || !cfg->sys || !cfg->net || !cfg->root || !cfg->files.open || !cfg->store.create) return CART_ERR_INVALID;
    mod_weread_t *m = (mod_weread_t *)cfg->sys->alloc_fn(cfg->sys->ctx, sizeof(*m) + sizeof(wr_hal_t));
    if (!m) return CART_ERR_NOMEM;
    memset(m, 0, sizeof(*m));
    m->sys = *cfg->sys;
    m->cfg = *cfg;
    m->cfg.sys = &m->sys;
    wr_hal_t *net = (wr_hal_t *)(void *)(m + 1);
    *net = *cfg->net;
    m->cfg.net = net;
    m->notes.sys = &m->sys;
    atomic_init(&m->alive, 0u);
    atomic_init(&m->busy, false);
    atomic_init(&m->stopped, false);
    *out = m;
    return CART_OK;
}

cart_err_t mod_weread_destroy(mod_weread_t *m)
{
    if (!m) return CART_OK;
    if (atomic_load(&m->alive) != 0u) return CART_ERR_BUSY;
    if (m->client) wr_qr_session_free(m->client, &m->code);
    wk_notes_clear(&m->notes);
    shelf_drop(m, m->shelf);
    book_drop(m->book);
    if (m->client) wr_client_destroy(m->client);
    give(m, m);
    return CART_OK;
}
