#include "rdr_priv.h"

#include <string.h>

/* A book that comes from another module, one chapter at a time. */

bool rdr_remote_is(const rdr_doc_t *d, size_t *name)
{
    const void *colon = d->copy ? NULL : memchr(d->uri, ':', d->uri_len);
    if (!colon || !d->books.open) return false;
    *name = (size_t)((const uint8_t *)colon - d->uri) + 1u;
    return true;
}

/* ---- Files of its chapters ---- */

static ikb_err_t read_at(void *ctx, uint64_t offset, void *dst, size_t n)
{
    const rdr_slot_t *s = (const rdr_slot_t *)ctx;
    rdr_doc_t *d = s->doc;
    if (atomic_load_explicit(&d->budget.cancelled, memory_order_relaxed)) return IKB_ERR_ABORTED;
    if (offset > s->size || n > s->size - offset) return IKB_ERR_FORMAT;
    d->io_err = d->files.read_at(d->files.ctx, s->file, offset, dst, n);
    return d->io_err == CART_OK ? IKB_OK : IKB_ERR_IO;
}

static ikb_err_t get_size(void *ctx, uint64_t *out)
{
    *out = ((const rdr_slot_t *)ctx)->size;
    return IKB_OK;
}

static uint32_t count(void *ctx) { return ((const rdr_doc_t *)ctx)->chapters; }

static ikb_err_t meta(void *ctx, uint32_t i, rd_chapter_meta_t *out)
{
    const rdr_doc_t *d = (const rdr_doc_t *)ctx;
    if (i >= d->chapters) return IKB_ERR_INVALID_ARG;
    /* missing only says what open() is about to find out. */
    *out = (rd_chapter_meta_t){.chapter_uid = d->remote.uid[i], .text_raw_size = (uint32_t)(d->prefix[i + 1u] - d->prefix[i])};
    return IKB_OK;
}

static ikb_err_t open_chapter(void *ctx, uint32_t i, ikc_reader_t *out)
{
    rdr_doc_t *d = (rdr_doc_t *)ctx;
    rdr_slot_t *s = d->remote.slot;
    while (s < d->remote.slot + RDR_SLOTS && s->file) ++s;
    if (s == d->remote.slot + RDR_SLOTS) return IKB_ERR_LIMIT;
    cart_err_t err = d->books.part(d->books.ctx, d->remote.book, i, &d->remote.part);
    if (err == CART_OK) {
        err = d->files.open(d->files.ctx, d->remote.part.path, strlen(d->remote.part.path), &s->file, &s->size);
    }
    if (err != CART_OK) {
        s->file = NULL;
        d->io_err = err;
        return err == CART_ERR_NOT_FOUND ? IKB_ERR_NOT_FOUND : IKB_ERR_IO;
    }
    s->doc = d;
    s->io = (ikb_io_t){.read_at = read_at, .get_size = get_size, .ctx = s};
    ikb_limits_t limits;
    ikb_limits_default(&limits);
    const ikb_err_t bad = ikc_open_slice(out, &s->io, d->remote.part.offset, d->remote.part.size, &limits);
    if (bad != IKB_OK) {
        d->files.close(d->files.ctx, s->file);
        s->file = NULL;
    }
    return bad;
}

static void close_chapter(void *ctx, uint32_t i, ikc_reader_t *ch)
{
    rdr_doc_t *d = (rdr_doc_t *)ctx;
    (void)i;
    for (uint32_t k = 0u; k < RDR_SLOTS; ++k) {
        rdr_slot_t *s = &d->remote.slot[k];
        if (!s->file || ch->io.ctx != s) continue;
        d->files.close(d->files.ctx, s->file);
        s->file = NULL;
    }
}

/* ---- The book ---- */

#define CHAPTERS_MAX 100000u

cart_err_t rdr_remote_open(rdr_doc_t *d, size_t name)
{
    rdr_remote_t *r = &d->remote;
    d->is_remote = true;
    cart_err_t err = d->books.open(d->books.ctx, d->app_gen, (const char *)d->uri + name, d->uri_len - name, &r->info, &r->book);
    if (err != CART_OK) {
        r->book = NULL;
        return err;
    }
    const uint32_t n = r->info.chapters;
    if (n == 0u) return CART_ERR_FAULT;
    if (n > CHAPTERS_MAX) return CART_ERR_QUOTA;
    r->sums = (uint64_t *)rdr_budget_alloc(&d->budget, ((size_t)n + 1u) * sizeof(*r->sums));
    r->uid = (uint32_t *)rdr_budget_alloc(&d->budget, (size_t)n * sizeof(*r->uid));
    r->length = (atomic_uint *)rdr_budget_alloc(&d->budget, (size_t)n * sizeof(*r->length));
    if (!r->sums || !r->uid || !r->length) return d->budget.refused ? CART_ERR_QUOTA : CART_ERR_NOMEM;
    r->sums[0] = 0u;
    for (uint32_t i = 0u; i < n; ++i) {
        d->books.chapter(d->books.ctx, r->book, i, &r->chapter);
        r->uid[i] = r->chapter.uid;
        atomic_init(&r->length[i], 0u);
        r->sums[i + 1u] = r->sums[i] + (r->chapter.size != 0u ? r->chapter.size : 1u);
    }
    d->prefix = r->sums;
    d->chapters = d->toc_entries = n;
    d->source = (rd_source_t){count, meta, open_chapter, close_chapter, d};
    return CART_OK;
}

void rdr_remote_close(rdr_doc_t *d)
{
    rdr_remote_t *r = &d->remote;
    for (uint32_t k = 0u; k < RDR_SLOTS; ++k) {
        if (r->slot[k].file) d->files.close(d->files.ctx, r->slot[k].file);
    }
    rdr_budget_free(&d->budget, r->mark);
    rdr_budget_free(&d->budget, r->length);
    rdr_budget_free(&d->budget, r->uid);
    rdr_budget_free(&d->budget, r->sums);
    if (r->book) d->books.close(d->books.ctx, r->book);
    *r = (rdr_remote_t){0};
}

cart_err_t rdr_remote_there(rdr_doc_t *d, uint32_t chapter)
{
    return chapter < d->chapters ? d->books.part(d->books.ctx, d->remote.book, chapter, &d->remote.part) : CART_ERR_INVALID;
}

const cart_book_chapter_t *rdr_remote_chapter(rdr_doc_t *d, uint32_t i)
{
    d->books.chapter(d->books.ctx, d->remote.book, i, &d->remote.chapter);
    return &d->remote.chapter;
}

uint32_t rdr_remote_rev(const rdr_doc_t *d)
{
    return d->is_remote ? d->books.rev(d->books.ctx, d->remote.book) : 0u;
}

/* ---- Marks of others ---- */

void rdr_remote_length(rdr_doc_t *d, uint32_t chapter, uint32_t size)
{
    atomic_store_explicit(&d->remote.length[chapter], size + 1u, memory_order_relaxed);
}

/* Without memory there are none. */
void rdr_remote_marks(rdr_doc_t *d, const rdr_text_t *t)
{
    rdr_remote_t *r = &d->remote;
    const uint32_t rev = rdr_remote_rev(d);
    if (r->marked == t->chapter + 1u && r->rev == rev) return;
    r->marks = 0u;
    for (uint32_t tries = 0u; tries < 2u; ++tries) {
        const uint32_t n = d->books.marks(d->books.ctx, r->book, t->chapter, t->size, t->crc, r->mark, r->cap);
        if (n <= r->cap) {
            r->marks = n;
            break;
        }
        rdr_budget_free(&d->budget, r->mark);
        r->mark = (cart_book_mark_t *)rdr_budget_alloc(&d->budget, n * sizeof(*r->mark));
        r->cap = r->mark ? n : 0u;
        if (!r->mark) break;
    }
    d->budget.refused = false;
    r->marked = t->chapter + 1u;
    r->rev = rev;
}

/* The shortest says most about the place. */
const cart_book_mark_t *rdr_remote_mark_at(const rdr_doc_t *d, uint32_t chapter, uint32_t offset)
{
    const rdr_remote_t *r = &d->remote;
    const cart_book_mark_t *best = NULL;
    if (!d->is_remote || r->marked != chapter + 1u) return NULL;
    for (uint32_t i = 0u; i < r->marks; ++i) {
        const cart_book_mark_t *k = &r->mark[i];
        if (offset < k->offset || offset - k->offset >= k->length) continue;
        if (!best || k->length < best->length) best = k;
    }
    return best;
}
