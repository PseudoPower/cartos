#include "rdr_priv.h"

#include <string.h>

/* ---- Budget ---- */

typedef union {
    size_t      size;
    max_align_t align;
} head_t;

void *rdr_budget_alloc(void *budget, size_t n)
{
    rdr_budget_t *b = (rdr_budget_t *)budget;
    if (atomic_load_explicit(&b->cancelled, memory_order_relaxed)) return NULL;
    if (n > b->limit || sizeof(head_t) > b->limit - n || n + sizeof(head_t) > b->limit - b->used) {
        b->refused = true;
        return NULL;
    }
    head_t *h = (head_t *)b->sys->alloc_fn(b->sys->ctx, n + sizeof(*h));
    if (!h) return NULL;
    h->size = n + sizeof(*h);
    b->used += h->size;
    return h + 1;
}

void rdr_budget_free(void *budget, void *p)
{
    rdr_budget_t *b = (rdr_budget_t *)budget;
    if (!p) return;
    head_t *h = (head_t *)p - 1;
    b->used -= h->size;
    b->sys->free_fn(b->sys->ctx, h);
}

/* ---- Source ---- */

static ikb_err_t read_at(void *ctx, uint64_t offset, void *dst, size_t n)
{
    rdr_doc_t *d = (rdr_doc_t *)ctx;
    if (atomic_load_explicit(&d->budget.cancelled, memory_order_relaxed)) return IKB_ERR_ABORTED;
    if (offset > d->size || n > d->size - offset) return IKB_ERR_FORMAT;
    if (d->copy) {
        memcpy(dst, d->copy + offset, n);
        return IKB_OK;
    }
    d->io_err = d->files.read_at(d->files.ctx, d->file, offset, dst, n);
    return d->io_err == CART_OK ? IKB_OK : IKB_ERR_IO;
}

static ikb_err_t get_size(void *ctx, uint64_t *out)
{
    *out = ((const rdr_doc_t *)ctx)->size;
    return IKB_OK;
}

static cart_err_t explain(rdr_doc_t *d, ikb_err_t err)
{
    const bool refused = d->budget.refused;
    const cart_err_t io = d->io_err;
    d->budget.refused = false;
    d->io_err = CART_OK;
    if (err != IKB_OK && atomic_load(&d->budget.cancelled)) return CART_ERR_STALE;
    switch (err) {
    case IKB_OK:              return CART_OK;
    case IKB_ERR_NOMEM:       return refused ? CART_ERR_QUOTA : CART_ERR_NOMEM;
    case IKB_ERR_LIMIT:       return CART_ERR_QUOTA;
    case IKB_ERR_IO:          return io != CART_OK ? io : CART_ERR_IO;
    case IKB_ERR_UNSUPPORTED: return CART_ERR_VERSION;
    case IKB_ERR_INVALID_ARG: return CART_ERR_INVALID;
    default:                  return CART_ERR_FAULT; /* damaged, or no book at all */
    }
}

static ikb_alloc_t allocator(rdr_doc_t *d)
{
    return (ikb_alloc_t){.alloc = rdr_budget_alloc, .free = rdr_budget_free, .ctx = &d->budget};
}

cart_err_t rdr_doc_open(rdr_doc_t *d)
{
    if (!d->copy) {
        const cart_err_t err = d->files.open(d->files.ctx, (const char *)d->uri, d->uri_len, &d->file, &d->size);
        if (err != CART_OK) {
            d->file = NULL;
            return err;
        }
    }
    const ikb_io_t io = {.read_at = read_at, .get_size = get_size, .ctx = d};
    ikb_limits_t limits;
    ikb_limits_default(&limits);
    ikb_err_t err = ikb_open(&d->book, &io, &limits);
    const ikb_alloc_t alloc = allocator(d);
    if (err == IKB_OK) err = rd_source_from_ikb(&d->index, &d->book, &alloc, &d->source);
    /* ibreader can do without the cached index, GET_PROGRESS and RESOLVE cannot. */
    if (err == IKB_OK && (!d->index.prefix_bytes || !d->index.chapter_uids)) err = IKB_ERR_NOMEM;
    if (err == IKB_OK && d->index.chapter_count == 0u) err = IKB_ERR_FORMAT;
    return explain(d, err);
}

void rdr_doc_close(rdr_doc_t *d)
{
    if (d->in_session) rd_session_close(&d->session);
    d->in_session = false;
    rd_source_ikb_free(&d->index);
    if (d->file) d->files.close(d->files.ctx, d->file);
    d->file = NULL;
}

/* ---- Layout ---- */

bool rdr_view_same(const rdr_view_t *a, const rdr_view_t *b)
{
    return a->width == b->width && a->height == b->height && a->style.font_px == b->style.font_px &&
           a->style.line_percent == b->style.line_percent && a->style.margin_x == b->style.margin_x &&
           a->style.margin_y == b->style.margin_y && a->style.justify == b->style.justify;
}

/* Room for four characters and two lines. */
bool rdr_view_ok(const rdr_view_t *v)
{
    const uint32_t line = (uint32_t)v->style.font_px * v->style.line_percent / 100u;
    return v->width <= INT16_MAX && v->height <= INT16_MAX &&
           2u * (uint32_t)v->style.margin_x + 4u * v->style.font_px <= v->width &&
           2u * (uint32_t)v->style.margin_y + 2u * line <= v->height;
}

static rd_layout_cfg_t layout_cfg(rdr_doc_t *d, const rdr_view_t *v)
{
    rd_layout_cfg_t c;
    rd_layout_cfg_default(&c);
    c.viewport_w = v->width;
    c.viewport_h = v->height;
    c.margin_left = c.margin_right = v->style.margin_x;
    c.margin_top = c.margin_bottom = v->style.margin_y;
    c.base_size_px = v->style.font_px;
    c.justify = v->style.justify;
    const rd_text_style_t body = {.size_px = v->style.font_px};
    const int32_t gap = (int32_t)((uint32_t)v->style.font_px * v->style.line_percent / 100u) -
                        d->font.resolve(d->font.ctx, &body)->line_height;
    c.line_gap = (int16_t)(gap > 0 ? gap : 0); /* negative would mean automatic */
    return c;
}

static ikb_err_t start_session(rdr_doc_t *d, const rdr_view_t *v, cart_reader_loc_t at)
{
    if (d->in_session) rd_session_close(&d->session);
    d->in_session = false;
    const ikb_alloc_t alloc = allocator(d);
    rd_session_cfg_t cfg;
    rd_session_cfg_default(&cfg);
    cfg.source = &d->source;
    cfg.font = &d->font;
    cfg.image_decoder = &d->images;
    cfg.alloc = &alloc;
    cfg.layout_cfg = layout_cfg(d, v);
    const rd_position_t pos = {.chapter_uid = d->index.chapter_uids[at.chapter], .text_offset = at.offset};
    const ikb_err_t err = rd_session_open(&d->session, &cfg, &pos);
    d->in_session = err == IKB_OK;
    if (d->in_session) d->laid_out = *v;
    return err;
}

/* Makes the page with this location current. Changing chapters holds two of them
 * for a moment. When they do not both fit, the old one goes first. */
static ikb_err_t seek(rdr_doc_t *d, const rdr_view_t *v, cart_reader_loc_t at)
{
    rd_session_t *s = &d->session;
    const bool same_view = d->in_session && rdr_view_same(&d->laid_out, v);
    const bool same_chapter = d->in_session && s->cur.chapter_index == at.chapter;
    ikb_err_t err = IKB_ERR_NOMEM;
    if (same_view) {
        err = rd_session_goto_chapter(s, at.chapter, at.offset);
    } else if (same_chapter) {
        const rd_layout_cfg_t cfg = layout_cfg(d, v);
        err = rd_session_set_layout_cfg(s, &cfg);
        if (err == IKB_OK) {
            d->laid_out = *v;
            err = rd_session_goto_chapter(s, at.chapter, at.offset);
        }
    }
    if (err != IKB_ERR_NOMEM || atomic_load(&d->budget.cancelled)) return err;
    d->budget.refused = false;
    err = start_session(d, v, at);
    /* Chapters may share a UID; the index decides. */
    if (err == IKB_OK && s->cur.chapter_index != at.chapter) {
        err = rd_session_goto_chapter(s, at.chapter, at.offset);
    }
    return err;
}

/* A page that starts where its neighbour does could never be reached or left by
 * location. Such pages are passed over so that turning always makes progress. */
static void describe(const rdr_doc_t *d, rdr_page_t *page)
{
    const rd_session_t *s = &d->session;
    const uint32_t ch = s->cur.chapter_index, chapters = d->index.chapter_count;
    const uint32_t pages = s->cur.missing ? 1u : s->cur.layout.page_count;
    const rd_layout_t *l = &s->cur.layout;
    const uint32_t n = s->cur_page;
    const uint32_t start = s->cur.missing ? 0u : rd_layout_page_offset(l, n);
    uint32_t next = n + 1u, prev = n;
    while (next < pages && rd_layout_page_offset(l, next) <= start) ++next;
    while (prev > 0u && rd_layout_page_offset(l, prev) >= start) --prev;
    const bool has_prev = n > 0u && rd_layout_page_offset(l, prev) < start;

    cart_reader_page_t *m = &page->meta;
    *m = (cart_reader_page_t){.start = {ch, start}, .prev = {ch, start}, .next = {ch, start}};
    if (next < pages) m->next.offset = rd_layout_page_offset(l, next);
    else if (ch + 1u < chapters) m->next = (cart_reader_loc_t){ch + 1u, 0u};
    else m->flags |= CART_READER_PAGE_LAST;
    if (has_prev) m->prev.offset = rd_layout_page_offset(l, prev);
    else if (ch > 0u) m->prev = (cart_reader_loc_t){ch - 1u, UINT32_MAX};
    else m->flags |= CART_READER_PAGE_FIRST;
    page->from = has_prev ? start : 0u;
    page->last = next < pages ? m->next.offset - 1u : UINT32_MAX;
}

cart_err_t rdr_doc_draw(rdr_doc_t *d, const rdr_view_t *v, cart_reader_loc_t at, rdr_page_t *page)
{
    page->drawn = false;
    ikb_err_t err = seek(d, v, at);
    if (err == IKB_OK) {
        rd_fb_t fb = {
            .pixels = page->rows, .width = page->desc.width, .height = page->desc.height,
            .stride = page->desc.stride,
            .fmt = page->desc.fmt == CART_PIX_I1 ? IKB_PIX_I1 : page->desc.fmt == CART_PIX_I4 ? IKB_PIX_I4 : IKB_PIX_L8
        };
        err = rd_session_raster_page(&d->session, &fb);
    }
    if (err == IKB_OK) {
        describe(d, page);
        page->view = *v;
        page->drawn = true;
    }
    return explain(d, err);
}

cart_err_t rdr_doc_load(rdr_doc_t *d, uint32_t chapter, uint32_t *out_length)
{
    const uint64_t length = d->index.prefix_bytes[chapter + 1u] - d->index.prefix_bytes[chapter];
    *out_length = length > UINT32_MAX ? UINT32_MAX : (uint32_t)length;
    if (!d->in_session) return CART_OK; /* size and style of the first page are not known yet */
    const rdr_view_t v = d->laid_out;
    return explain(d, seek(d, &v, (cart_reader_loc_t){chapter, 0u}));
}

/* ---- Table of contents ---- */

typedef struct {
    const cart_reader_toc_req_t *q;
    cart_wr_t                   *w;
    cart_reader_toc_head_t      *head;
    uint32_t                     chapters;
} toc_t;

static bool toc_entry(uint32_t index, const ikb_toc_entry_t *e, const char *title, uint16_t len,
                      bool truncated, void *ctx)
{
    (void)truncated;
    toc_t *t = (toc_t *)ctx;
    if (index < t->q->offset) return true;
    if (t->head->count >= t->q->limit) return false;
    cart_reader_toc_t out = {
        .at = {e->chapter_index < t->chapters ? e->chapter_index : t->chapters - 1u, e->text_offset},
        .level = e->level
    };
    size_t n = len < sizeof(out.title) - 1u ? len : sizeof(out.title) - 1u;
    while (n > 0u && n < len && ((uint8_t)title[n] & 0xC0u) == 0x80u) --n; /* whole characters */
    if (cart_utf8_valid((const uint8_t *)title, n)) memcpy(out.title, title, n);
    cart_reader_toc_encode(t->w, &out);
    ++t->head->count;
    t->head->next_offset = index + 1u;
    return true;
}

cart_err_t rdr_doc_toc(rdr_doc_t *d, const cart_reader_toc_req_t *q, cart_wr_t *entries,
                       cart_reader_toc_head_t *head)
{
    *head = (cart_reader_toc_head_t){.next_offset = q->offset};
    toc_t t = {q, entries, head, d->index.chapter_count};
    ikb_err_t err = IKB_OK;
    if (q->offset < d->book.hdr.toc_count) {
        const ikb_alloc_t alloc = allocator(d);
        err = ikb_read_toc(&d->book, &alloc, toc_entry, &t);
        if (err == IKB_ERR_ABORTED && !atomic_load(&d->budget.cancelled)) err = IKB_OK; /* we had enough */
    }
    head->end = head->next_offset >= d->book.hdr.toc_count;
    return explain(d, err);
}

/* ---- Progress ---- */

uint32_t rdr_doc_parts(const rdr_doc_t *d, const cart_reader_page_t *at)
{
    if ((at->flags & CART_READER_PAGE_LAST) != 0u) return CART_READER_PARTS;
    const uint64_t total = d->index.prefix_bytes[d->index.chapter_count];
    const uint64_t done = d->index.prefix_bytes[at->start.chapter] + at->start.offset;
    if (total == 0u) return 0u;
    return done >= total ? CART_READER_PARTS : (uint32_t)(done * CART_READER_PARTS / total);
}

cart_reader_loc_t rdr_doc_resolve(const rdr_doc_t *d, uint32_t parts)
{
    const uint64_t *prefix = d->index.prefix_bytes;
    const uint32_t n = d->index.chapter_count;
    if (parts >= CART_READER_PARTS) return (cart_reader_loc_t){n - 1u, UINT32_MAX};
    /* Rounded up, so that a page's own parts lead back to it and not before it. */
    const uint64_t want = (prefix[n] * parts + CART_READER_PARTS - 1u) / CART_READER_PARTS;
    uint32_t lo = 0u, hi = n; /* prefix[lo] <= want */
    while (hi - lo > 1u) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (prefix[mid] <= want) lo = mid;
        else hi = mid;
    }
    return (cart_reader_loc_t){lo, (uint32_t)(want - prefix[lo])};
}
