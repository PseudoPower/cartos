#include "stub_reader.h"

#include "pixel_fixture.h"

#define BOOK_PAGES (STUB_READER_CHAPTERS * STUB_READER_PAGES)

struct stub_reader_doc {
    atomic_uint          refs;
    stub_reader_t       *owner;
    cart_mem_ticket_t    ticket;
    cart_reader_style_t  style;
    cart_reader_render_t last; /* width 0 until something was rendered */
};

typedef struct {
    cart_surface_desc_t desc; /* first: callbacks get its address */
    atomic_uint         refs;
    stub_reader_t      *owner;
    cart_mem_ticket_t   ticket;
    uint8_t             rows[FIXTURE_BYTES];
} page_t;

typedef struct {
    cart_blob_desc_t  desc;
    stub_reader_t    *owner;
    cart_mem_ticket_t ticket;
    uint8_t           data[];
} blob_t;

/* Storage first, then the charge. */
static void give_back(stub_reader_t *s, void *ptr, cart_mem_ticket_t ticket)
{
    hl_free(s->env, ptr);
    assert(cart_mem_release(cart_host_memory(s->env->host), ticket) == CART_OK);
}

/* ---- Pages ---- */

static void page_retain(const cart_surface_desc_t *d)
{
    atomic_fetch_add(&((page_t *)(void *)(uintptr_t)d)->refs, 1u);
}

static void page_release(const cart_surface_desc_t *d)
{
    page_t *p = (page_t *)(void *)(uintptr_t)d;
    const unsigned before = atomic_fetch_sub(&p->refs, 1u);
    assert(before > 0u);
    if (before > 1u) return;
    atomic_fetch_add(&p->owner->pages_freed, 1u);
    give_back(p->owner, p, p->ticket);
}

size_t stub_reader_page_bytes(void) { return sizeof(page_t); }

void stub_reader_page_dtor(void *ptr, void *ctx)
{
    (void)ctx;
    page_release(&((page_t *)ptr)->desc);
}

cart_surface_desc_t *stub_reader_page(stub_reader_t *s, cart_pixel_fmt_t fmt,
                                      cart_refresh_hint_t hint, cart_mem_ticket_t ticket)
{
    page_t *p = (page_t *)hl_alloc(s->env, sizeof(*p));
    if (!p) return NULL;
    memcpy(p->rows, fixture_rows, sizeof(p->rows));
    p->desc = (cart_surface_desc_t){
        .width = fixture_width(fmt), .height = FIXTURE_HEIGHT, .stride = FIXTURE_STRIDE, .fmt = fmt,
        .refresh_hint = hint, .pixels = p->rows, .pixel_bytes = sizeof(p->rows),
        .retain = page_retain, .release = page_release
    };
    atomic_init(&p->refs, 1u);
    p->owner = s;
    p->ticket = ticket;
    atomic_fetch_add(&s->pages_made, 1u);
    return &p->desc;
}

/* ---- Documents and blobs ---- */

static void doc_unref(stub_reader_doc_t *d)
{
    if (!d || atomic_fetch_sub(&d->refs, 1u) > 1u) return;
    atomic_fetch_sub(&d->owner->docs_live, 1u);
    give_back(d->owner, d, d->ticket);
}

static void doc_dtor(void *ptr, void *ctx)
{
    (void)ctx;
    doc_unref((stub_reader_doc_t *)ptr);
}

static void blob_dtor(void *ptr, void *ctx)
{
    (void)ctx;
    blob_t *b = (blob_t *)ptr;
    give_back(b->owner, b, b->ticket);
}

/* ---- Locations ---- */

static bool loc_ok(cart_reader_loc_t l)
{
    return l.chapter < STUB_READER_CHAPTERS;
}

static uint32_t page_of(cart_reader_loc_t l)
{
    const uint32_t page = l.offset / STUB_READER_CHARS;
    return l.chapter * STUB_READER_PAGES + (page < STUB_READER_PAGES ? page : STUB_READER_PAGES - 1u);
}

static cart_reader_loc_t loc_of(uint32_t page)
{
    return (cart_reader_loc_t){
        page / STUB_READER_PAGES, page % STUB_READER_PAGES * STUB_READER_CHARS
    };
}

/* Like a real engine: the last page of the chapter before, place unknown. */
static cart_reader_loc_t loc_before(uint32_t page)
{
    if (page == 0u) return loc_of(0u);
    if (page % STUB_READER_PAGES != 0u) return loc_of(page - 1u);
    return (cart_reader_loc_t){page / STUB_READER_PAGES - 1u, UINT32_MAX};
}

/* ---- Jobs ---- */

static void job_drop(stub_reader_t *s, stub_reader_job_t *j)
{
    cart_mem_ledger_t *mem = cart_host_memory(s->env->host);
    if (j->result_ticket) assert(cart_mem_release(mem, j->result_ticket) == CART_OK);
    give_back(s, j->input, j->input_ticket);
    doc_unref(j->doc);
}

/* Fills res and payload. Moves the result ticket into the object it makes. */
static cart_err_t produce(stub_reader_t *s, stub_reader_job_t *j, cart_wr_t *payload,
                          cart_async_resource_t *res)
{
    cart_err_t err = CART_OK;
    void *made = NULL;
    if (j->op == CART_READER_OP_OPEN) {
        stub_reader_doc_t *d = (stub_reader_doc_t *)hl_alloc(s->env, sizeof(*d));
        if (!d) return CART_ERR_NOMEM;
        memset(d, 0, sizeof(*d));
        atomic_init(&d->refs, 1u);
        d->owner = s;
        d->ticket = j->result_ticket;
        d->style = (cart_reader_style_t){.font_px = 24u, .line_percent = 150u};
        atomic_fetch_add(&s->docs_live, 1u);
        made = d;
        *res = (cart_async_resource_t){.type_id = CART_TYPE_READER_DOC, .ptr = d, .dtor = doc_dtor};
        cart_reader_pair_encode(payload, STUB_READER_CHAPTERS, STUB_READER_CHAPTERS);
    } else if (j->op == CART_READER_OP_LOAD_CHAPTER) {
        uint32_t doc, chapter;
        assert(cart_reader_pair_decode(j->input, j->input_len, &doc, &chapter));
        cart_reader_pair_encode(payload, chapter, STUB_READER_PAGES * STUB_READER_CHARS);
    } else if (j->op == CART_READER_OP_RENDER) {
        cart_reader_render_t q;
        assert(cart_reader_render_decode(j->input, j->input_len, &q));
        cart_surface_desc_t *page = stub_reader_page(s, (cart_pixel_fmt_t)q.format,
                                                     (cart_refresh_hint_t)q.hint, j->result_ticket);
        if (!page) return CART_ERR_NOMEM;
        made = page;
        *res = (cart_async_resource_t){
            .type_id = CART_TYPE_SURFACE, .ptr = page, .dtor = stub_reader_page_dtor
        };
        const uint32_t n = page_of(q.at);
        const cart_reader_page_t meta = {
            .start = loc_of(n),
            .prev = loc_before(n),
            .next = loc_of(n + 1u < BOOK_PAGES ? n + 1u : n),
            .flags = (n == 0u ? (uint32_t)CART_READER_PAGE_FIRST : 0u) |
                     (n + 1u == BOOK_PAGES ? (uint32_t)CART_READER_PAGE_LAST : 0u)
        };
        cart_reader_page_encode(payload, &meta);
        assert(pthread_mutex_lock(&s->mu) == 0);
        j->doc->last = q;
        j->doc->last.at = meta.start;
        s->last_width = q.width;
        s->last_height = q.height;
        assert(pthread_mutex_unlock(&s->mu) == 0);
    } else if (j->op == CART_READER_OP_PREFETCH) {
        atomic_fetch_add(&s->prefetches, 1u);
    } else if (j->op == CART_READER_OP_GET_TOC) {
        cart_reader_toc_req_t q;
        assert(cart_reader_toc_req_decode(j->input, j->input_len, &q));
        blob_t *b = (blob_t *)hl_alloc(s->env, j->result_bytes);
        if (!b) return CART_ERR_NOMEM;
        made = b;
        cart_wr_t w = cart_wr_init(b->data, j->result_bytes - sizeof(*b));
        cart_reader_toc_head_t h = {.next_offset = q.offset};
        while (h.count < q.limit && h.next_offset < STUB_READER_CHAPTERS) {
            cart_reader_toc_t t = {.at = {h.next_offset, 0u}, .title = "第?章"};
            t.title[3] = (char)('1' + (int)h.next_offset);
            cart_reader_toc_encode(&w, &t);
            ++h.next_offset;
            ++h.count;
        }
        assert(!w.bad);
        h.end = h.next_offset >= STUB_READER_CHAPTERS;
        cart_reader_toc_head_encode(payload, &h);
        b->desc = (cart_blob_desc_t){b->data, (uint32_t)w.len};
        b->owner = s;
        b->ticket = j->result_ticket;
        *res = (cart_async_resource_t){.type_id = CART_TYPE_BLOB, .ptr = b, .dtor = blob_dtor};
    }
    if (made) {
        err = cart_mem_commit(cart_host_memory(s->env->host), j->result_ticket, j->result_bytes);
        assert(err == CART_OK);
        j->result_ticket = 0u; /* the object carries it now */
    }
    return err;
}

bool stub_reader_run_one(stub_reader_t *s)
{
    assert(pthread_mutex_lock(&s->mu) == 0);
    if (s->queued == 0u) {
        assert(pthread_mutex_unlock(&s->mu) == 0);
        return false;
    }
    stub_reader_job_t j = s->job[0];
    --s->queued;
    memmove(&s->job[0], &s->job[1], s->queued * sizeof(s->job[0]));
    assert(pthread_mutex_unlock(&s->mu) == 0);

    uint8_t payload[CART_EVENT_INLINE_MAX];
    cart_wr_t w = cart_wr_init(payload, sizeof(payload));
    cart_async_resource_t res = {.type_id = CART_TYPE_NONE};
    const cart_err_t err = produce(s, &j, &w, &res);
    assert(!w.bad);
    const cart_err_t sent = cart_complete_async(s->env->host, j.account.app_gen, j.req_id, err,
                                                payload, err == CART_OK ? w.len : 0u,
                                                res.type_id ? &res : NULL);
    assert(sent == CART_OK || sent == CART_ERR_STALE);
    job_drop(s, &j);
    return true;
}

/* Checks a request completely and sizes its result. */
static cart_err_t examine(stub_reader_t *s, cart_host_t *host, uint16_t op, const uint8_t *req,
                          size_t len, stub_reader_doc_t **out_doc, size_t *out_bytes)
{
    cart_handle_t doc = CART_HANDLE_INVALID;
    bool ok = false;
    *out_bytes = 0u;
    *out_doc = NULL;
    switch (op) {
    case CART_READER_OP_OPEN: {
        cart_reader_source_t src;
        if (!cart_reader_source_decode(req, len, &src)) return CART_ERR_INVALID;
        if (src.kind == CART_READER_SOURCE_BLOB && !cart_handle_get(host, src.blob, CART_TYPE_BLOB)) {
            return CART_ERR_NOT_FOUND;
        }
        *out_bytes = sizeof(stub_reader_doc_t);
        return CART_OK;
    }
    case CART_READER_OP_LOAD_CHAPTER: {
        uint32_t chapter;
        ok = cart_reader_pair_decode(req, len, &doc, &chapter) && chapter < STUB_READER_CHAPTERS;
        break;
    }
    case CART_READER_OP_RENDER: {
        cart_reader_render_t q;
        ok = cart_reader_render_decode(req, len, &q) && loc_ok(q.at) &&
             (q.format == CART_PIX_I1 || q.format == CART_PIX_I4);
        doc = ok ? q.doc : doc;
        *out_bytes = sizeof(page_t);
        break;
    }
    case CART_READER_OP_PREFETCH: {
        cart_rd_t r = cart_rd_init(req, len);
        doc = cart_rd_u32(&r);
        ok = cart_rd_done(&r);
        break;
    }
    case CART_READER_OP_GET_TOC: {
        cart_reader_toc_req_t q;
        ok = cart_reader_toc_req_decode(req, len, &q);
        if (!ok) break;
        doc = q.doc;
        const uint32_t left = q.offset < STUB_READER_CHAPTERS ? STUB_READER_CHAPTERS - q.offset : 0u;
        *out_bytes = sizeof(blob_t) + (left < q.limit ? left : q.limit) * CART_READER_TOC_SIZE;
        break;
    }
    default:
        break;
    }
    if (!ok) return CART_ERR_INVALID;
    (void)s;
    *out_doc = (stub_reader_doc_t *)cart_handle_get(host, doc, CART_TYPE_READER_DOC);
    return *out_doc ? CART_OK : CART_ERR_NOT_FOUND;
}

static cart_err_t reader_start(void *ctx, cart_host_t *host, cart_mem_account_t account,
                               uint32_t req_id, uint16_t op, const uint8_t *req, size_t req_len)
{
    stub_reader_t *s = (stub_reader_t *)ctx;
    cart_mem_ledger_t *mem = cart_host_memory(host);
    stub_reader_job_t j = {.op = op, .req_id = req_id, .account = account, .input_len = req_len};
    cart_err_t err = examine(s, host, op, req, req_len, &j.doc, &j.result_bytes);
    if (err != CART_OK) return err;

    err = cart_mem_reserve(mem, account, req_len, &j.input_ticket);
    if (err != CART_OK) return err;
    if (j.result_bytes) {
        err = cart_mem_reserve(mem, account, j.result_bytes, &j.result_ticket);
        if (err != CART_OK) {
            assert(cart_mem_release(mem, j.input_ticket) == CART_OK);
            return err;
        }
    }
    j.input = (uint8_t *)hl_alloc(s->env, req_len);
    if (j.input) {
        memcpy(j.input, req, req_len);
        assert(cart_mem_commit(mem, j.input_ticket, req_len) == CART_OK);
    }
    if (j.doc) atomic_fetch_add(&j.doc->refs, 1u);

    bool queued = false;
    if (j.input) {
        assert(pthread_mutex_lock(&s->mu) == 0);
        queued = s->queued < STUB_READER_JOBS;
        if (queued) s->job[s->queued++] = j;
        assert(pthread_mutex_unlock(&s->mu) == 0);
    }
    if (queued) return CART_OK;
    err = j.input ? CART_ERR_BUSY : CART_ERR_NOMEM;
    job_drop(s, &j);
    return err;
}

static cart_err_t reader_call(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                              const uint8_t *req, size_t req_len, uint8_t *resp, size_t *resp_io_len)
{
    (void)account;
    stub_reader_t *s = (stub_reader_t *)ctx;
    cart_rd_t r = cart_rd_init(req, req_len);
    cart_handle_t h = CART_HANDLE_INVALID;
    cart_reader_style_t style = {0};
    uint32_t parts = 0u;
    switch (op) {
    case CART_READER_OP_SET_STYLE:
        if (!cart_reader_style_decode(req, req_len, &h, &style)) return CART_ERR_INVALID;
        break;
    case CART_READER_OP_GET_STYLE:
    case CART_READER_OP_GET_PROGRESS:
        h = cart_rd_u32(&r);
        if (!cart_rd_done(&r)) return CART_ERR_INVALID;
        break;
    case CART_READER_OP_RESOLVE:
        if (!cart_reader_pair_decode(req, req_len, &h, &parts) || parts > CART_READER_PARTS) {
            return CART_ERR_INVALID;
        }
        break;
    default:
        return CART_ERR_INVALID;
    }
    stub_reader_doc_t *d = (stub_reader_doc_t *)cart_handle_get(host, h, CART_TYPE_READER_DOC);
    if (!d) return CART_ERR_NOT_FOUND;

    cart_wr_t w = cart_wr_init(resp, resp && resp_io_len ? *resp_io_len : 0u);
    assert(pthread_mutex_lock(&s->mu) == 0);
    if (op == CART_READER_OP_SET_STYLE) {
        d->style = style;
    } else if (op == CART_READER_OP_GET_STYLE) {
        cart_reader_style_encode(&w, h, &d->style);
    } else if (op == CART_READER_OP_GET_PROGRESS) {
        cart_reader_loc_encode(&w, d->last.at);
        cart_wr_u32(&w, page_of(d->last.at) * CART_READER_PARTS / (BOOK_PAGES - 1u));
    } else {
        cart_reader_loc_encode(&w, loc_of(parts * (BOOK_PAGES - 1u) / CART_READER_PARTS));
    }
    assert(pthread_mutex_unlock(&s->mu) == 0);
    if (w.bad) return CART_ERR_OVERFLOW;
    if (resp_io_len) *resp_io_len = w.len;
    return CART_OK;
}

/* Queued work is cancelled here. A running job settles through the host. */
static void reader_unload(void *ctx, cart_host_t *host, uint32_t old_app_gen)
{
    (void)host;
    stub_reader_t *s = (stub_reader_t *)ctx;
    for (;;) {
        stub_reader_job_t j = {0};
        bool found = false;
        assert(pthread_mutex_lock(&s->mu) == 0);
        for (uint32_t i = 0u; i < s->queued && !found; ++i) {
            if (s->job[i].account.app_gen != old_app_gen) continue;
            found = true;
            j = s->job[i];
            --s->queued;
            memmove(&s->job[i], &s->job[i + 1u], (s->queued - i) * sizeof(s->job[0]));
        }
        assert(pthread_mutex_unlock(&s->mu) == 0);
        if (!found) return;
        job_drop(s, &j);
    }
}

void stub_reader_init(stub_reader_t *s, hl_env_t *env, uint16_t version)
{
    memset(s, 0, sizeof(*s));
    s->env = env;
    atomic_init(&s->pages_made, 0u);
    atomic_init(&s->pages_freed, 0u);
    atomic_init(&s->docs_live, 0u);
    atomic_init(&s->prefetches, 0u);
    assert(pthread_mutex_init(&s->mu, NULL) == 0);
    s->svc = (cart_service_t){
        .name = CART_READER_SERVICE, .version = version, .ctx = s,
        .memory = {.max_app_bytes = UINT32_MAX},
        .call_sync = reader_call, .call_async = reader_start, .on_app_unload = reader_unload
    };
}

void stub_reader_deinit(stub_reader_t *s)
{
    assert(s->queued == 0u && atomic_load(&s->docs_live) == 0u);
    assert(atomic_load(&s->pages_made) == atomic_load(&s->pages_freed));
    assert(pthread_mutex_destroy(&s->mu) == 0);
}
