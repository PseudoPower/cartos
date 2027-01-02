#include "rdr_priv.h"

#include "ikb/ikb_codec.h"

#include <string.h>

#define JOBS 16u
#define PLACE_US 5000000u /* on one page, then it is worth writing down */

typedef struct {
    uint16_t              op;
    uint32_t              req_id;
    uint32_t              app_gen;
    rdr_doc_t            *doc;
    rdr_page_t           *page;  /* RENDER and PREFETCH draw here */
    bool                  spare; /* RENDER: the page comes from the PREFETCH before it */
    bool                  due;   /* PREFETCH: leaves its page behind */
    rdr_view_t            view;
    cart_reader_loc_t     at;
    uint8_t               hint;
    cart_reader_toc_req_t toc;   /* and GET_MARKS */
    uint32_t              mark;  /* GET_NOTE, UNMARK; BOOKMARK: on; LOOKUP, MARK_WORD: length */
    uint16_t              style; /* MARK, with the note in blob; SELECT: how */
    uint16_t              note_len; /* KNOW: of the word */
    int16_t               x, y;
    struct blob          *blob;
} job_t;

typedef struct blob {
    cart_blob_desc_t   desc; /* first: the handle points here */
    mod_ibreader_t    *m;
    cart_mem_ledger_t *ledger;
    cart_mem_ticket_t  ticket;
    size_t             cap;
    uint8_t            data[];
} blob_t;

struct mod_ibreader {
    cart_sys_hal_t     sys;
    mod_ibreader_cfg_t cfg;
    atomic_uint        alive; /* documents, pages and blobs */
    /* Under sys's lock. The host is never called with it held. */
    job_t              job[JOBS];
    uint32_t           queued;
    bool               running;
    rdr_doc_t         *current; /* of the running job or step */
    rdr_doc_t         *shelving;/* being converted; its handle is there, or about to be */
    uint16_t           svc_id;
    /* */
    rdr_dict_t         dict;    /* worker */
    atomic_bool        urgent;  /* jobs wait, or the host does */
    atomic_bool        held;    /* no steps for now */
    bool               untold;  /* worker: news the host had no room for */
    /* Where the book shown last is open. Under sys's lock; set by the worker. */
    struct {
        rdr_progress_t now;
        bool           unsaved;
        bool           writing;
        uint8_t        file[RDR_PLACE_FILE]; /* whoever set writing */
        uint64_t       due; /* 0 = at once: in another chapter, or the book is closed */
    } place;
    /* How pages look, for all books. Under sys's lock. */
    struct {
        cart_reader_style_t now;
        uint8_t             taps[CART_READER_TAPS];
        bool                known;   /* chosen or read, or there is none to read */
        bool                unsaved;
        bool                writing;
    } style;
};

#define RETRY_US 50000u

static void lock(mod_ibreader_t *m) { m->sys.lock_fn(m->sys.ctx); }
static void unlock(mod_ibreader_t *m) { m->sys.unlock_fn(m->sys.ctx); }

/* ---- The place in the book ---- */

static rdr_writer_t writer(const mod_ibreader_t *m)
{
    rdr_writer_t by = {.now = m->cfg.unix_s ? m->cfg.unix_s() : 0u, .random = m->cfg.random};
    memcpy(by.device, m->cfg.device_id, sizeof(by.device));
    return by;
}

/* ---- How pages look ---- */

#define STYLE_PATH "cartos/user/reading.set"
#define STYLE_WORK "cartos/user/reading.new"
/* "CRS2", as SET_STYLE has it, as SET_TAPS has it, sum. "CRS1" was without the taps. */
#define STYLE_FILE (4u + CART_READER_STYLE_SIZE + CART_READER_TAPS_SIZE + 4u)

/* Any thread. */
static void save_style(mod_ibreader_t *m)
{
    uint8_t file[STYLE_FILE];
    void *f = NULL;
    lock(m);
    const bool go = m->style.unsaved && !m->style.writing;
    const cart_reader_style_t now = m->style.now;
    uint8_t taps[CART_READER_TAPS];
    memcpy(taps, m->style.taps, sizeof(taps));
    if (go) {
        m->style.unsaved = false;
        m->style.writing = true;
    }
    unlock(m);
    if (!go) return;
    cart_wr_t w = cart_wr_init(file, sizeof(file));
    cart_wr_bytes(&w, "CRS2", 4u);
    cart_reader_style_encode(&w, 0u, &now);
    cart_reader_taps_encode(&w, taps);
    cart_wr_u32(&w, ikb_crc32(file, w.len));
    const cart_store_api_t *store = &m->cfg.store;
    if (!w.bad && store->create(store->ctx, STYLE_WORK, sizeof(STYLE_WORK) - 1u, &f) == CART_OK) {
        const bool ok = store->write_at(store->ctx, f, 0u, file, sizeof(file)) == CART_OK;
        (void)store->finish(store->ctx, f, ok ? STYLE_PATH : NULL, ok ? sizeof(STYLE_PATH) - 1u : 0u);
    }
    lock(m);
    m->style.writing = false;
    unlock(m);
}

/* Worker, before the document is anybody's. */
static void first_style(mod_ibreader_t *m, rdr_doc_t *d)
{
    uint8_t file[STYLE_FILE];
    void *f = NULL;
    uint64_t size = 0u;
    cart_handle_t none;
    cart_reader_style_t kept;
    uint8_t taps[CART_READER_TAPS];
    bool ok = false, with_taps = false;
    lock(m);
    const bool known = m->style.known;
    unlock(m);
    if (!known && m->cfg.store.create && m->cfg.files.open &&
        m->cfg.files.open(m->cfg.files.ctx, STYLE_PATH, sizeof(STYLE_PATH) - 1u, &f, &size) == CART_OK) {
        const size_t n = size == sizeof(file) - CART_READER_TAPS_SIZE ? (size_t)size : sizeof(file);
        ok = size == n && m->cfg.files.read_at(m->cfg.files.ctx, f, 0u, file, n) == CART_OK;
        m->cfg.files.close(m->cfg.files.ctx, f);
        cart_rd_t sum = cart_rd_init(file + n - 4u, 4u);
        ok = ok && memcmp(file, n == sizeof(file) ? "CRS2" : "CRS1", 4u) == 0 &&
             cart_rd_u32(&sum) == ikb_crc32(file, n - 4u) &&
             cart_reader_style_decode(file + 4, CART_READER_STYLE_SIZE, &none, &kept);
        with_taps = ok && n == sizeof(file) &&
                    cart_reader_taps_decode(file + 4 + CART_READER_STYLE_SIZE, CART_READER_TAPS_SIZE, taps);
    }
    lock(m);
    if (ok && !m->style.known) m->style.now = kept;
    if (with_taps && !m->style.known) memcpy(m->style.taps, taps, sizeof(taps));
    m->style.known = true;
    d->style = m->style.now;
    unlock(m);
}

/* Any thread. What cannot be written is given up until the next page. */
static void save_place(mod_ibreader_t *m)
{
    const rdr_writer_t by = writer(m);
    size_t n = 0u;
    lock(m);
    const uint64_t book = m->place.now.book;
    if (m->place.unsaved && !m->place.writing) {
        n = rdr_place_encode(m->place.file, &m->place.now, &by);
        m->place.unsaved = false;
        m->place.writing = true;
    }
    unlock(m);
    if (n == 0u) return;
    (void)rdr_place_save(&m->cfg.store, book, m->place.file, n);
    lock(m);
    m->place.writing = false;
    unlock(m);
}

/* Worker: this page is shown. */
static void note_place(mod_ibreader_t *m, rdr_doc_t *d, const rdr_page_t *page)
{
    if (d->left.book == 0u) return;
    const rdr_anchor_t *at = &page->anchor;
    const bool finished = (page->meta.flags & CART_READER_PAGE_LAST) != 0u;
    lock(m);
    const bool other = m->place.now.book != d->left.book;
    unlock(m);
    if (other) save_place(m);
    lock(m);
    rdr_progress_t *now = &m->place.now;
    if (other) *now = d->now;
    const bool turned = now->at.chapter != at->chapter;
    /* A page that still shows the place, in another style for example, leaves it alone. */
    const bool moved = turned || now->at.offset < page->from || now->at.offset > page->last ||
                       (now->sequence != 0u && at->text_size != 0u && now->at.text_crc != at->text_crc);
    if (moved || now->finished != finished) {
        if (moved || now->sequence == 0u) now->at = *at;
        now->finished = finished;
        if (turned) m->place.due = 0u;
        else if (!m->place.unsaved || m->place.due != 0u) m->place.due = m->sys.now_us(m->sys.ctx) + PLACE_US;
        if (!m->place.unsaved) ++now->sequence;
        m->place.unsaved = true;
    }
    d->now = *now;
    unlock(m);
}

static bool place_due(mod_ibreader_t *m)
{
    lock(m);
    const bool due = m->place.unsaved && m->place.due <= m->sys.now_us(m->sys.ctx);
    unlock(m);
    return due;
}

/* With nothing else to do: until the place or the words have to be written. */
static uint32_t place_wait(mod_ibreader_t *m)
{
    lock(m);
    const uint64_t now = m->sys.now_us(m->sys.ctx), due = m->place.due;
    const bool unsaved = m->place.unsaved, style = m->style.unsaved;
    unlock(m);
    const uint64_t words = rdr_words_wait(&m->dict), place = !unsaved ? UINT64_MAX : due <= now ? 0u : due - now;
    const uint64_t wait = words < place ? words : place;
    return style || wait == 0u ? CART_WORK_NOW : wait == UINT64_MAX ? CART_WORK_IDLE : (uint32_t)wait;
}

/* Charged, then allocated. */
static cart_err_t obtain(mod_ibreader_t *m, cart_mem_ledger_t *ledger, cart_mem_account_t account,
                         size_t bytes, size_t extra, void **out, cart_mem_ticket_t *ticket)
{
    cart_err_t err = cart_mem_reserve(ledger, account, bytes + extra, ticket);
    if (err != CART_OK) return err;
    *out = m->sys.alloc_fn(m->sys.ctx, bytes);
    err = *out ? cart_mem_commit(ledger, *ticket, bytes + extra) : CART_ERR_NOMEM;
    if (err != CART_OK) {
        m->sys.free_fn(m->sys.ctx, *out);
        (void)cart_mem_release(ledger, *ticket);
        return err;
    }
    atomic_fetch_add(&m->alive, 1u);
    return CART_OK;
}

static void give_back(mod_ibreader_t *m, cart_mem_ledger_t *ledger, void *p, cart_mem_ticket_t ticket)
{
    m->sys.free_fn(m->sys.ctx, p);
    (void)cart_mem_release(ledger, ticket);
    atomic_fetch_sub(&m->alive, 1u);
}

/* ---- Pages ---- */

static void page_retain(const cart_surface_desc_t *s)
{
    atomic_fetch_add_explicit(&((rdr_page_t *)(uintptr_t)s)->refs, 1u, memory_order_relaxed);
}

static void page_release(const cart_surface_desc_t *s)
{
    rdr_page_t *p = (rdr_page_t *)(uintptr_t)s;
    if (atomic_fetch_sub_explicit(&p->refs, 1u, memory_order_acq_rel) == 1u) {
        give_back(p->m, p->ledger, p, p->ticket);
    }
}

static void page_drop(rdr_page_t *p)
{
    if (p) page_release(&p->desc);
}

static void page_dtor(void *ptr, void *ctx)
{
    (void)ctx;
    page_drop((rdr_page_t *)ptr);
}

static uint32_t stride_of(const rdr_view_t *v)
{
    return v->format == CART_PIX_I1 ? (v->width + 7u) / 8u
         : v->format == CART_PIX_I4 ? (v->width + 1u) / 2u : v->width;
}

static size_t page_bytes(const rdr_view_t *v)
{
    return sizeof(rdr_page_t) + (size_t)stride_of(v) * v->height;
}

/* A blank page, or an old one of the same size put to new use. */
static void page_prepare(rdr_page_t *p, const rdr_view_t *v)
{
    p->drawn = false;
    p->desc = (cart_surface_desc_t){
        .width = v->width, .height = v->height, .stride = (uint16_t)stride_of(v),
        .fmt = (cart_pixel_fmt_t)v->format, .pixels = p->rows, .pixel_bytes = p->bytes - sizeof(*p),
        .retain = page_retain, .release = page_release
    };
}

static cart_err_t page_new(rdr_doc_t *d, cart_mem_account_t account, const rdr_view_t *v, rdr_page_t **out)
{
    void *p = NULL;
    cart_mem_ticket_t ticket = 0u;
    cart_mem_ledger_t *ledger = cart_host_memory(d->host);
    const size_t bytes = page_bytes(v);
    const cart_err_t err = obtain(d->m, ledger, account, bytes, 0u, &p, &ticket);
    if (err != CART_OK) return err;
    rdr_page_t *page = (rdr_page_t *)p;
    memset(page, 0, sizeof(*page));
    atomic_init(&page->refs, 1u);
    page->m = d->m;
    page->ledger = ledger;
    page->ticket = ticket;
    page->bytes = bytes;
    page_prepare(page, v);
    *out = page;
    return CART_OK;
}

static bool page_shows(const rdr_page_t *p, const rdr_view_t *v, cart_reader_loc_t at)
{
    return p->drawn && p->desc.fmt == (cart_pixel_fmt_t)v->format && rdr_view_same(&p->view, v) &&
           p->meta.start.chapter == at.chapter && at.offset >= p->from && at.offset <= p->last;
}

/* ---- Documents and blobs ---- */

static void doc_drop(rdr_doc_t *d)
{
    if (!d || atomic_fetch_sub_explicit(&d->refs, 1u, memory_order_acq_rel) > 1u) return;
    mod_ibreader_t *m = d->m;
    page_drop(d->spare);
    rdr_doc_close(d);
    m->sys.free_fn(m->sys.ctx, d->copy);
    give_back(m, cart_host_memory(d->host), d, d->ticket);
}

static void doc_dtor(void *ptr, void *ctx)
{
    (void)ctx;
    rdr_doc_t *d = (rdr_doc_t *)ptr;
    lock(d->m);
    mod_ibreader_t *m = d->m;
    if (m->shelving == d) m->shelving = NULL;
    const bool left = m->place.unsaved && m->place.now.book == d->left.book;
    if (left) m->place.due = 0u;
    unlock(m);
    doc_drop(d);
    rdr_words_hurry(&m->dict);
    if (left || atomic_load(&m->dict.held)) cart_notify(&m->cfg.notify);
}

static void blob_drop(blob_t *b)
{
    if (b) give_back(b->m, b->ledger, b, b->ticket);
}

static void blob_dtor(void *ptr, void *ctx)
{
    (void)ctx;
    blob_drop((blob_t *)ptr);
}

static cart_err_t doc_new(mod_ibreader_t *m, cart_host_t *host, cart_mem_account_t account,
                          const cart_reader_source_t *src, rdr_doc_t **out)
{
    const cart_blob_desc_t *blob = NULL;
    if (src->kind == CART_READER_SOURCE_BLOB) {
        blob = (const cart_blob_desc_t *)cart_handle_get(host, src->blob, CART_TYPE_BLOB);
        if (!blob) return CART_ERR_NOT_FOUND;
        if (blob->len == 0u) return CART_ERR_FAULT;
    } else if (!m->cfg.files.open) {
        return CART_ERR_DENIED;
    }
    const size_t copy = blob ? blob->len : 0u;
    if (copy > SIZE_MAX - sizeof(rdr_doc_t) - m->cfg.doc_bytes) return CART_ERR_QUOTA;
    void *p = NULL;
    cart_mem_ticket_t ticket = 0u;
    const cart_err_t err = obtain(m, cart_host_memory(host), account, sizeof(rdr_doc_t),
                                  (m->cfg.doc_bytes - sizeof(rdr_doc_t)) + copy, &p, &ticket);
    if (err != CART_OK) return err;
    rdr_doc_t *d = (rdr_doc_t *)p;
    memset(d, 0, sizeof(*d));
    atomic_init(&d->refs, 1u);
    atomic_init(&d->budget.cancelled, false);
    d->m = m;
    d->host = host;
    d->app_gen = account.app_gen;
    d->ticket = ticket;
    d->budget.sys = &m->sys;
    d->budget.limit = m->cfg.doc_bytes - sizeof(rdr_doc_t);
    d->files = m->cfg.files;
    d->store = m->cfg.store;
    d->dirs = m->cfg.dirs;
    d->dict = &m->dict;
    d->books = m->cfg.books;
    d->urgent = &m->urgent;
    d->images = rdr_image_decoder(&d->budget);
    if (m->cfg.font) rdr_font_init(&d->faces, m->cfg.font, m->cfg.two_tone, &d->font);
    else rd_builtin_font_init(&d->plain, &d->font);
    if (blob) {
        d->copy = (uint8_t *)m->sys.alloc_fn(m->sys.ctx, copy);
        if (!d->copy) {
            doc_drop(d);
            return CART_ERR_NOMEM;
        }
        memcpy(d->copy, blob->data, copy);
        d->size = copy;
    } else {
        memcpy(d->uri, src->uri, src->uri_len);
        d->uri_len = src->uri_len;
    }
    *out = d;
    return CART_OK;
}

/* ---- Worker ---- */

static void job_drop(mod_ibreader_t *m, job_t *j)
{
    lock(m);
    if (j->due) j->doc->spare_due = false;
    if (j->spare) j->doc->spare_taken = false;
    unlock(m);
    page_drop(j->page);
    blob_drop(j->blob);
    doc_drop(j->doc);
}

static cart_err_t do_render(mod_ibreader_t *m, job_t *j, cart_wr_t *w, cart_async_resource_t *res)
{
    rdr_doc_t *d = j->doc;
    if (j->spare) {
        lock(m);
        j->page = d->spare;
        d->spare = NULL;
        d->spare_taken = false;
        j->spare = false;
        unlock(m);
    }
    if (!j->page) return CART_ERR_FAULT; /* cannot happen: jobs run in order */
    const cart_err_t place = rdr_doc_locate(d, &j->at);
    if (place != CART_OK) return place;
    if (!page_shows(j->page, &j->view, j->at) || !rdr_doc_fresh(d, j->page)) {
        page_prepare(j->page, &j->view);
        const cart_err_t err = rdr_doc_draw(d, &j->view, j->at, j->page);
        if (err != CART_OK) return err;
    }
    j->page->desc.refresh_hint = (cart_refresh_hint_t)j->hint;
    cart_reader_page_encode(w, &j->page->meta);
    lock(m);
    d->shown = true;
    d->last_view = j->view;
    d->last_meta = j->page->meta;
    unlock(m);
    note_place(m, d, j->page);
    *res = (cart_async_resource_t){.type_id = CART_TYPE_SURFACE, .ptr = j->page, .dtor = page_dtor};
    j->page = NULL;
    return CART_OK;
}

/* Failing to guess ahead is no error: the page is drawn when it is asked for. */
static void do_prefetch(mod_ibreader_t *m, job_t *j)
{
    if (!j->due) return;
    rdr_doc_t *d = j->doc;
    lock(m);
    const bool wanted = !d->spare_taken && d->shown && (d->last_meta.flags & CART_READER_PAGE_LAST) == 0u;
    const rdr_view_t view = d->last_view;
    const cart_reader_loc_t at = d->last_meta.next;
    unlock(m);
    if (wanted && page_bytes(&view) == j->page->bytes) {
        page_prepare(j->page, &view);
        (void)rdr_doc_draw(d, &view, at, j->page);
    }
    lock(m);
    d->spare_due = false;
    j->due = false;
    if (d->spare_taken || j->page->drawn) {
        d->spare = j->page;
        j->page = NULL;
    }
    unlock(m);
}

static cart_err_t blob_new(mod_ibreader_t *m, rdr_doc_t *d, cart_mem_account_t account, size_t cap, blob_t **out)
{
    void *p = NULL;
    cart_mem_ticket_t ticket = 0u;
    cart_mem_ledger_t *ledger = cart_host_memory(d->host);
    const cart_err_t err = obtain(m, ledger, account, sizeof(blob_t) + cap, 0u, &p, &ticket);
    if (err != CART_OK) return err;
    *out = (blob_t *)p;
    **out = (blob_t){.m = m, .ledger = ledger, .ticket = ticket, .cap = cap};
    return CART_OK;
}

static void hand_over(job_t *j, size_t len, cart_async_resource_t *res)
{
    j->blob->desc = (cart_blob_desc_t){j->blob->data, (uint32_t)len};
    *res = (cart_async_resource_t){.type_id = CART_TYPE_BLOB, .ptr = j->blob, .dtor = blob_dtor};
    j->blob = NULL;
}

/* All that is about the page shown last, and about marks. */
static cart_err_t do_marks(mod_ibreader_t *m, job_t *j, cart_wr_t *w, cart_async_resource_t *res)
{
    rdr_doc_t *d = j->doc;
    const rdr_writer_t by = writer(m);
    cart_err_t err = CART_OK;
    size_t len = 0u;
    lock(m);
    const bool shown = d->shown;
    const rdr_view_t view = d->last_view;
    const cart_reader_loc_t at = d->last_meta.start;
    unlock(m);
    const bool on_page = j->op == CART_READER_OP_SELECT || j->op == CART_READER_OP_BOOKMARK ||
                         j->op == CART_READER_OP_LOOKUP || j->op == CART_READER_OP_MARK_WORD;
    const cart_reader_lookup_t look = {.at = j->at, .length = j->mark, .index = (uint16_t)j->x, .state = j->style};
    if (!shown && on_page) return CART_ERR_INVALID;
    switch (j->op) {
    case CART_READER_OP_SELECT: {
        cart_reader_selection_t s;
        err = rdr_doc_select(d, &view, at, (cart_reader_select_t)j->style, j->x, j->y, &s);
        cart_reader_selection_encode(w, &s);
        return err;
    }
    case CART_READER_OP_MARK: {
        uint32_t mark = 0u;
        const cart_reader_mark_req_t q = {
            .mark = j->mark, .style = j->style, .note_len = j->note_len, .note = j->blob ? j->blob->data : NULL
        };
        err = rdr_doc_mark(d, &by, &q, &mark);
        cart_wr_u32(w, mark);
        return err;
    }
    case CART_READER_OP_UNMARK:
        return rdr_marks_remove(d, &by, j->mark);
    case CART_READER_OP_LOOKUP: {
        cart_reader_word_t head;
        cart_wr_t text = cart_wr_init(j->blob->data, j->blob->cap);
        err = rdr_doc_lookup(d, &view, &look, &head, &text);
        if (err == CART_OK && text.bad) err = CART_ERR_FAULT;
        if (err != CART_OK) return err;
        cart_reader_word_encode(w, &head);
        if (text.len != 0u) hand_over(j, text.len, res);
        return CART_OK;
    }
    case CART_READER_OP_MARK_WORD:
        return rdr_doc_mark_word(d, &by, &view, &look);
    case CART_READER_OP_BOOKMARK:
        return rdr_doc_bookmark(d, &by, &view, at, j->mark != 0u);
    case CART_READER_OP_GET_NOTE:
        err = rdr_marks_note(d, j->mark, j->blob->data, j->blob->cap, &len);
        if (err == CART_OK && len != 0u) hand_over(j, len, res);
        return err;
    default: { /* GET_MARKS */
        cart_reader_marks_head_t head;
        cart_wr_t entries = cart_wr_init(j->blob->data, j->blob->cap);
        err = rdr_marks_list(d, &j->toc, &entries, &head);
        if (err == CART_OK && entries.bad) err = CART_ERR_FAULT;
        if (err != CART_OK) return err;
        cart_reader_marks_head_encode(w, &head);
        hand_over(j, entries.len, res);
        return CART_OK;
    }
    }
}

static cart_err_t run(mod_ibreader_t *m, job_t *j, cart_wr_t *w, cart_async_resource_t *res)
{
    rdr_doc_t *d = j->doc;
    cart_err_t err = CART_OK;
    switch (j->op) {
    case CART_READER_OP_OPEN:
        save_place(m); /* it may be this book's */
        first_style(m, d);
        err = rdr_doc_open(d);
        if (err != CART_OK) return err;
        cart_reader_pair_encode(w, d->chapters, d->toc_entries);
        atomic_fetch_add_explicit(&d->refs, 1u, memory_order_relaxed);
        if (d->shelved) {
            lock(m);
            m->shelving = d;
            unlock(m);
        }
        *res = (cart_async_resource_t){.type_id = CART_TYPE_READER_DOC, .ptr = d, .dtor = doc_dtor};
        return CART_OK;
    case CART_READER_OP_LOAD_CHAPTER: {
        uint32_t length = 0u;
        err = rdr_doc_load(d, j->at.chapter, &length);
        cart_reader_pair_encode(w, j->at.chapter, length);
        return err;
    }
    case CART_READER_OP_RENDER:
        return do_render(m, j, w, res);
    case CART_READER_OP_PREFETCH:
        do_prefetch(m, j);
        return CART_OK;
    case CART_READER_OP_GET_TOC: {
        cart_reader_toc_head_t head;
        cart_wr_t entries = cart_wr_init(j->blob->data, j->blob->cap);
        err = rdr_doc_toc(d, &j->toc, &entries, &head);
        if (err == CART_OK && entries.bad) err = CART_ERR_FAULT;
        if (err != CART_OK) return err;
        cart_reader_toc_head_encode(w, &head);
        hand_over(j, entries.len, res);
        return CART_OK;
    }
    default:
        return do_marks(m, j, w, res);
    }
}

/* False when the queue of the host is full. */
static bool tell(const mod_ibreader_t *m, const rdr_doc_t *d)
{
    const cart_event_t ev = cart_reader_news_encode(m->svc_id, d->app_gen);
    return cart_post_event(d->host, &ev) != CART_ERR_OVERFLOW;
}

/* Nobody waits for anything: some more of the conversion. */
static uint32_t step(mod_ibreader_t *m)
{
    lock(m);
    rdr_doc_t *d = atomic_load(&m->held) ? NULL : m->shelving;
    if (d) {
        atomic_fetch_add_explicit(&d->refs, 1u, memory_order_relaxed);
        m->current = d;
        m->running = true;
    }
    unlock(m);
    if (!d) return place_wait(m);
    bool news = false;
    const bool more = !atomic_load(&d->budget.cancelled) && (d->over || rdr_doc_step(d, &news));
    if (!more) d->over = true;
    m->untold = (news || m->untold) && !tell(m, d);
    lock(m);
    m->current = NULL;
    m->running = false;
    if (d->over && !m->untold && m->shelving == d) m->shelving = NULL;
    const bool rest = m->shelving != NULL || m->queued != 0u;
    unlock(m);
    const bool wait = d->over && m->untold;
    doc_drop(d);
    return !rest ? place_wait(m) : wait ? RETRY_US : CART_WORK_NOW;
}

uint32_t mod_ibreader_work(void *ctx)
{
    mod_ibreader_t *m = (mod_ibreader_t *)ctx;
    lock(m);
    if (m->queued == 0u) {
        unlock(m);
        save_style(m);
        if (place_due(m)) save_place(m);
        if (rdr_words_wait(&m->dict) == 0u) rdr_words_save(&m->dict);
        if (atomic_load(&m->dict.held) && atomic_load(&m->alive) == 0u) rdr_dict_free(&m->dict); /* no book is open */
        return step(m);
    }
    job_t j = m->job[0];
    --m->queued;
    if (m->queued == 0u && !atomic_load(&m->held)) atomic_store(&m->urgent, false);
    memmove(&m->job[0], &m->job[1], m->queued * sizeof(m->job[0]));
    m->running = true;
    m->current = j.doc;
    unlock(m);

    uint8_t payload[CART_READER_PAGE_SIZE];
    cart_wr_t w = cart_wr_init(payload, sizeof(payload));
    cart_async_resource_t res = {.type_id = CART_TYPE_NONE};
    const cart_err_t err = run(m, &j, &w, &res);
    cart_host_t *host = j.doc->host;
    lock(m);
    m->current = NULL; /* an unload from here on has nothing to interrupt */
    unlock(m);
    /* STALE if the application is gone; the host then disposes of the result. */
    (void)cart_complete_async(host, j.app_gen, j.req_id, err, payload, err == CART_OK ? w.len : 0u,
                              res.type_id != CART_TYPE_NONE ? &res : NULL);
    job_drop(m, &j);
    lock(m);
    m->running = false;
    const bool more = m->queued != 0u || (m->shelving && !atomic_load(&m->held));
    unlock(m);
    return more ? CART_WORK_NOW : place_wait(m);
}

bool mod_ibreader_busy(mod_ibreader_t *m)
{
    lock(m);
    const bool busy = m->queued != 0u || m->running || (m->shelving && !atomic_load(&m->held)) ||
                      m->place.writing || (m->place.unsaved && m->place.due == 0u) || m->style.unsaved || m->style.writing;
    unlock(m);
    return busy || rdr_words_busy(&m->dict);
}

void mod_ibreader_hold(mod_ibreader_t *m, bool on)
{
    lock(m);
    atomic_store(&m->held, on);
    atomic_store(&m->urgent, on || m->queued != 0u);
    unlock(m);
    if (on) save_style(m);
    if (on) save_place(m);
    if (on) rdr_words_save(&m->dict);
    else cart_notify(&m->cfg.notify);
}

/* ---- Service ---- */

static rdr_doc_t *find(cart_host_t *host, cart_handle_t h)
{
    return (rdr_doc_t *)cart_handle_get(host, h, CART_TYPE_READER_DOC);
}

/* The page of a RENDER: what PREFETCH left or is about to leave, else a new one.
 * So at most two pages exist: the visible one and this. */
static cart_err_t render_page(mod_ibreader_t *m, cart_mem_account_t account, job_t *j)
{
    rdr_doc_t *d = j->doc;
    const size_t bytes = page_bytes(&j->view);
    rdr_page_t *old = NULL;
    lock(m);
    if (d->spare_due && !d->spare_taken && d->spare_bytes == bytes) {
        j->spare = d->spare_taken = true;
    } else if (!d->spare_taken) {
        old = d->spare;
        d->spare = NULL;
    }
    unlock(m);
    if (j->spare) return CART_OK;
    if (old && old->bytes == bytes) {
        j->page = old;
        return CART_OK;
    }
    page_drop(old);
    return page_new(d, account, &j->view, &j->page);
}

static cart_err_t prefetch_page(mod_ibreader_t *m, cart_mem_account_t account, job_t *j)
{
    rdr_doc_t *d = j->doc;
    if (!d->asked) return CART_ERR_INVALID; /* nothing to be after */
    const size_t bytes = page_bytes(&d->asked_view);
    lock(m);
    const bool pending = d->spare_due || d->spare_taken;
    rdr_page_t *page = pending ? NULL : d->spare;
    if (!pending) d->spare = NULL;
    unlock(m);
    if (pending) return CART_OK; /* one is enough */
    if (page && page->bytes != bytes) {
        page_drop(page);
        page = NULL;
    }
    if (!page) {
        const cart_err_t err = page_new(d, account, &d->asked_view, &page);
        if (err != CART_OK) return err;
    }
    j->page = page;
    lock(m);
    d->spare_due = j->due = true;
    d->spare_bytes = bytes;
    unlock(m);
    return CART_OK;
}

static cart_err_t toc_blob(mod_ibreader_t *m, cart_mem_account_t account, job_t *j)
{
    const uint32_t total = j->doc->toc_entries;
    const uint32_t left = j->toc.offset < total ? total - j->toc.offset : 0u;
    const size_t cap = (size_t)(left < j->toc.limit ? left : j->toc.limit) * CART_READER_TOC_SIZE;
    return blob_new(m, j->doc, account, cap, &j->blob);
}

/* How many there are only the worker knows; nobody shows many at a time. */
#define MARKS_AT_ONCE 32u
#define NOTE_MAX      16384u /* of the format */

static cart_err_t marks_blob(mod_ibreader_t *m, cart_mem_account_t account, job_t *j)
{
    if (j->toc.limit > MARKS_AT_ONCE) j->toc.limit = MARKS_AT_ONCE;
    return blob_new(m, j->doc, account, (size_t)j->toc.limit * CART_READER_MARK_SIZE, &j->blob);
}

/* Decodes and obtains everything the job needs. What it took is in j, also on
 * failure. */
static cart_err_t prepare(mod_ibreader_t *m, cart_host_t *host, cart_mem_account_t account,
                          const uint8_t *req, size_t len, job_t *j)
{
    cart_handle_t h = CART_HANDLE_INVALID;
    cart_reader_render_t q = {0};
    cart_reader_mark_req_t mark = {0};
    switch (j->op) {
    case CART_READER_OP_OPEN: {
        cart_reader_source_t src;
        if (!cart_reader_source_decode(req, len, &src)) return CART_ERR_INVALID;
        lock(m);
        m->svc_id = account.svc_id;
        unlock(m);
        return doc_new(m, host, account, &src, &j->doc);
    }
    case CART_READER_OP_LOAD_CHAPTER:
        if (!cart_reader_pair_decode(req, len, &h, &j->at.chapter)) return CART_ERR_INVALID;
        break;
    case CART_READER_OP_RENDER:
        if (!cart_reader_render_decode(req, len, &q)) return CART_ERR_INVALID;
        if (q.format != CART_PIX_I1 && q.format != CART_PIX_I4 && q.format != CART_PIX_L8) return CART_ERR_INVALID;
        h = q.doc;
        j->at = q.at;
        j->hint = q.hint;
        break;
    case CART_READER_OP_PREFETCH: {
        cart_rd_t r = cart_rd_init(req, len);
        h = cart_rd_u32(&r);
        if (!cart_rd_done(&r)) return CART_ERR_INVALID;
        break;
    }
    case CART_READER_OP_SELECT: {
        cart_reader_select_t how;
        if (!cart_reader_select_decode(req, len, &h, &how, &j->x, &j->y)) return CART_ERR_INVALID;
        j->style = (uint16_t)how;
        break;
    }
    case CART_READER_OP_MARK:
        if (!cart_reader_mark_req_decode(req, len, &mark)) return CART_ERR_INVALID;
        h = mark.doc;
        j->mark = mark.mark;
        j->style = mark.style;
        j->note_len = mark.note_len;
        break;
    case CART_READER_OP_UNMARK:
    case CART_READER_OP_BOOKMARK:
    case CART_READER_OP_GET_NOTE:
        if (!cart_reader_pair_decode(req, len, &h, &j->mark)) return CART_ERR_INVALID;
        break;
    case CART_READER_OP_LOOKUP:
    case CART_READER_OP_MARK_WORD: {
        cart_reader_lookup_t look;
        if (!cart_reader_lookup_decode(req, len, &look)) return CART_ERR_INVALID;
        h = look.doc;
        j->at = look.at;
        j->mark = look.length;
        j->x = look.index == CART_READER_KEEP ? -1 : (int16_t)look.index;
        j->style = look.state;
        break;
    }
    case CART_READER_OP_GET_MARKS:
    case CART_READER_OP_GET_TOC:
        if (!cart_reader_toc_req_decode(req, len, &j->toc)) return CART_ERR_INVALID;
        h = j->toc.doc;
        break;
    default:
        return CART_ERR_INVALID;
    }
    rdr_doc_t *d = find(host, h);
    if (!d) return CART_ERR_NOT_FOUND;
    if (j->at.chapter >= d->chapters) return CART_ERR_INVALID;
    atomic_fetch_add_explicit(&d->refs, 1u, memory_order_relaxed);
    j->doc = d;
    if (j->op == CART_READER_OP_GET_TOC) return toc_blob(m, account, j);
    if (j->op == CART_READER_OP_GET_MARKS) return marks_blob(m, account, j);
    if (j->op == CART_READER_OP_LOOKUP) return blob_new(m, d, account, RDR_LOOKUP_TEXT, &j->blob);
    if (j->op == CART_READER_OP_GET_NOTE) return blob_new(m, d, account, NOTE_MAX, &j->blob);
    if (mark.note && mark.note_len != 0u) {
        const cart_err_t err = blob_new(m, d, account, mark.note_len, &j->blob);
        if (err == CART_OK) memcpy(j->blob->data, mark.note, mark.note_len);
        return err;
    }
    if (j->op == CART_READER_OP_PREFETCH) return prefetch_page(m, account, j);
    if (j->op != CART_READER_OP_RENDER) return CART_OK;

    lock(m);
    j->view = (rdr_view_t){.width = q.width, .height = q.height, .format = q.format, .style = d->style};
    unlock(m);
    if (!rdr_view_ok(&j->view)) return CART_ERR_INVALID;
    const cart_err_t err = render_page(m, account, j);
    if (err == CART_OK) {
        d->asked = true;
        d->asked_view = j->view;
    }
    return err;
}

static cart_err_t call_async(void *ctx, cart_host_t *host, cart_mem_account_t account, uint32_t req_id,
                             uint16_t op, const uint8_t *req, size_t len)
{
    mod_ibreader_t *m = (mod_ibreader_t *)ctx;
    lock(m);
    const bool full = m->queued == JOBS; /* only this thread adds */
    unlock(m);
    if (full) return CART_ERR_BUSY;
    job_t j = {.op = op, .req_id = req_id, .app_gen = account.app_gen};
    const cart_err_t err = prepare(m, host, account, req, len, &j);
    if (err != CART_OK) {
        if (j.doc) job_drop(m, &j);
        return err;
    }
    lock(m);
    m->job[m->queued++] = j;
    atomic_store(&m->urgent, true);
    unlock(m);
    cart_notify(&m->cfg.notify);
    return CART_OK;
}

static cart_err_t call_sync(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                            const uint8_t *req, size_t len, uint8_t *resp, size_t *resp_len)
{
    (void)account;
    mod_ibreader_t *m = (mod_ibreader_t *)ctx;
    cart_wr_t w = cart_wr_init(resp, resp && resp_len ? *resp_len : 0u);
    cart_handle_t h = CART_HANDLE_INVALID;
    rdr_doc_t *d = NULL;
    if (op == CART_READER_OP_SET_STYLE) {
        cart_reader_style_t style;
        if (!cart_reader_style_decode(req, len, &h, &style)) return CART_ERR_INVALID;
        d = find(host, h);
        if (!d) return CART_ERR_NOT_FOUND;
        lock(m);
        const bool other = !cart_reader_style_same(&m->style.now, &style);
        d->style = m->style.now = style;
        m->style.known = true;
        if (other && m->cfg.store.create) m->style.unsaved = true;
        unlock(m);
        if (other) cart_notify(&m->cfg.notify);
    } else if (op == CART_READER_OP_SET_TAPS) {
        uint8_t taps[CART_READER_TAPS];
        if (!cart_reader_taps_decode(req, len, taps)) return CART_ERR_INVALID;
        lock(m);
        const bool other = memcmp(m->style.taps, taps, sizeof(taps)) != 0;
        memcpy(m->style.taps, taps, sizeof(taps));
        if (other && m->cfg.store.create) m->style.unsaved = true;
        unlock(m);
        if (other) cart_notify(&m->cfg.notify);
    } else if (op == CART_READER_OP_GET_TAPS) {
        if (len != 0u) return CART_ERR_INVALID;
        lock(m);
        cart_reader_taps_encode(&w, m->style.taps);
        unlock(m);
    } else if (op == CART_READER_OP_GET_STYLE) {
        cart_rd_t r = cart_rd_init(req, len);
        h = cart_rd_u32(&r);
        if (!cart_rd_done(&r)) return CART_ERR_INVALID;
        d = find(host, h);
        if (!d) return CART_ERR_NOT_FOUND;
        lock(m);
        const cart_reader_style_t style = d->style;
        unlock(m);
        cart_reader_style_encode(&w, h, &style);
    } else if (op == CART_READER_OP_GET_PROGRESS) {
        cart_rd_t r = cart_rd_init(req, len);
        h = cart_rd_u32(&r);
        if (!cart_rd_done(&r)) return CART_ERR_INVALID;
        d = find(host, h);
        if (!d) return CART_ERR_NOT_FOUND;
        lock(m);
        const cart_reader_page_t at = d->last_meta; /* the beginning until something is shown */
        unlock(m);
        cart_reader_loc_encode(&w, at.start);
        cart_wr_u32(&w, rdr_doc_parts(d, &at));
    } else if (op == CART_READER_OP_GET_PLACE) {
        cart_rd_t r = cart_rd_init(req, len);
        h = cart_rd_u32(&r);
        if (!cart_rd_done(&r)) return CART_ERR_INVALID;
        d = find(host, h);
        if (!d) return CART_ERR_NOT_FOUND;
        cart_reader_loc_encode(&w, d->place);
    } else if (op == CART_READER_OP_RESOLVE) {
        uint32_t parts = 0u;
        if (!cart_reader_pair_decode(req, len, &h, &parts) || parts > CART_READER_PARTS) return CART_ERR_INVALID;
        d = find(host, h);
        if (!d) return CART_ERR_NOT_FOUND;
        cart_reader_loc_encode(&w, rdr_doc_resolve(d, parts));
    } else if (op == CART_READER_OP_GET_STATE) {
        uint32_t chapter = 0u;
        if (!cart_reader_pair_decode(req, len, &h, &chapter)) return CART_ERR_INVALID;
        d = find(host, h);
        if (!d) return CART_ERR_NOT_FOUND;
        if (chapter >= d->chapters) return CART_ERR_INVALID;
        cart_reader_state_t state;
        rdr_doc_state(d, chapter, &state);
        cart_reader_state_encode(&w, &state);
    } else {
        return CART_ERR_INVALID;
    }
    if (w.bad) return CART_ERR_OVERFLOW;
    if (resp_len) *resp_len = w.len;
    return CART_OK;
}

static void on_unload(void *ctx, cart_host_t *host, uint32_t app_gen)
{
    (void)host;
    mod_ibreader_t *m = (mod_ibreader_t *)ctx;
    lock(m);
    if (m->current && m->current->app_gen == app_gen) atomic_store(&m->current->budget.cancelled, true);
    unlock(m);
    for (;;) {
        job_t j;
        bool found = false;
        lock(m);
        for (uint32_t i = 0u; i < m->queued && !found; ++i) {
            if (m->job[i].app_gen != app_gen) continue;
            found = true;
            j = m->job[i];
            --m->queued;
            memmove(&m->job[i], &m->job[i + 1u], (m->queued - i) * sizeof(j));
        }
        unlock(m);
        if (!found) return;
        job_drop(m, &j);
    }
}

cart_service_t mod_ibreader_service(mod_ibreader_t *m)
{
    return (cart_service_t){
        .name = CART_READER_SERVICE, .version = CART_READER_VERSION, .ctx = m,
        .memory = {.max_app_bytes = UINT32_MAX},
        .call_sync = call_sync, .call_async = call_async, .on_app_unload = on_unload
    };
}

cart_err_t mod_ibreader_create(const mod_ibreader_cfg_t *cfg, mod_ibreader_t **out)
{
    if (!cfg || !cfg->sys || !out || cfg->doc_bytes < 128u * 1024u) return CART_ERR_INVALID;
    mod_ibreader_t *m = (mod_ibreader_t *)cfg->sys->alloc_fn(cfg->sys->ctx, sizeof(*m));
    if (!m) return CART_ERR_NOMEM;
    memset(m, 0, sizeof(*m));
    m->sys = *cfg->sys;
    m->cfg = *cfg;
    m->cfg.sys = &m->sys;
    m->style.now = (cart_reader_style_t){
        .font_px = 32u, .line_percent = 160u, .margin_x = 36u, .margin_y = 40u, .justify = true
    };
    for (uint32_t i = 0u; i < CART_READER_TAPS; ++i) {
        static const uint8_t line[3] = {CART_READER_TAP_PREV, CART_READER_TAP_MENU, CART_READER_TAP_NEXT};
        m->style.taps[i] = line[i % 3u];
    }
    m->dict.sys = &m->sys;
    m->dict.files = cfg->files;
    m->dict.store = cfg->store;
    m->dict.dirs = cfg->dirs;
    m->dict.err = CART_ERR_NOT_FOUND;
    atomic_init(&m->dict.held, false);
    atomic_init(&m->alive, 0u);
    atomic_init(&m->urgent, false);
    atomic_init(&m->held, false);
    *out = m;
    return CART_OK;
}

cart_err_t mod_ibreader_destroy(mod_ibreader_t *m)
{
    if (!m) return CART_OK;
    if (atomic_load(&m->alive) != 0u) return CART_ERR_BUSY;
    save_style(m);
    save_place(m);
    rdr_words_save(&m->dict);
    if (mod_ibreader_busy(m)) return CART_ERR_BUSY;
    rdr_dict_free(&m->dict);
    m->sys.free_fn(m->sys.ctx, m);
    return CART_OK;
}

bool mod_ibreader_picture(void *ctx, const uint8_t *data, size_t len, uint16_t max, uint8_t *grey, uint16_t *side)
{
    mod_ibreader_t *m = (mod_ibreader_t *)ctx;
    rdr_budget_t budget = {.sys = &m->sys, .limit = 1024u * 1024u};
    atomic_init(&budget.cancelled, false);
    const rd_image_decoder_t d = rdr_image_decoder(&budget);
    const ikb_image_info_t info = {0};
    rd_bitmap_t b = {0};
    if (d.decode(d.ctx, &info, data, len, max, max, &b) != IKB_OK) return false;
    const uint16_t n = b.width < b.height ? b.width : b.height;
    const bool fits = n != 0u && n <= max; /* not if the decoder left it as it was */
    for (uint32_t y = 0u; y < n && fits; ++y) {
        memcpy(grey + (size_t)y * n, b.pixels + (size_t)(y + (b.height - n) / 2u) * b.stride + (b.width - n) / 2u, n);
    }
    *side = n;
    d.release(d.ctx, &b);
    return fits;
}
