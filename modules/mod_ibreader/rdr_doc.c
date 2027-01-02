#include "rdr_priv.h"

#include <string.h>

/* ---- Budget ---- */

typedef struct {
    _Alignas(max_align_t) size_t size;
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
    if (d->shelved && rdr_shelf_yields(&d->shelf)) return IKB_ERR_ABORTED;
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

static ikb_err_t open_ikb(rdr_doc_t *d)
{
    const ikb_alloc_t alloc = allocator(d);
    ikb_limits_t limits;
    ikb_limits_default(&limits);
    rd_ikb_source_t *index = &d->ikb.index;
    ikb_err_t err = ikb_open(&d->ikb.book, &d->io, &limits);
    if (err == IKB_OK) err = rd_source_from_ikb(index, &d->ikb.book, &alloc, &d->source);
    /* ibreader can do without the cached index, GET_PROGRESS and RESOLVE cannot. */
    if (err == IKB_OK && (!index->prefix_bytes || !index->chapter_uids)) err = IKB_ERR_NOMEM;
    if (err == IKB_OK && index->chapter_count == 0u) err = IKB_ERR_FORMAT;
    d->chapters = index->chapter_count;
    d->toc_entries = d->ikb.book.hdr.toc_count;
    d->prefix = index->prefix_bytes;
    return err;
}

static bool urgent(void *flag) { return atomic_load_explicit((const atomic_bool *)flag, memory_order_relaxed); }

/* What was made of this book before, in its place. */
static ikb_err_t open_finished(rdr_doc_t *d, const rdr_shelf_cfg_t *cfg, const char *key, bool *done)
{
    char path[RDR_SHELF_PATH];
    void *const archive = d->file;
    const uint64_t size = d->size;
    const size_t len = rdr_shelf_book(key, path);
    if (d->files.open(d->files.ctx, path, len, &d->file, &d->size) != CART_OK) {
        d->file = archive;
        d->size = size;
        return IKB_OK;
    }
    const ikb_err_t err = open_ikb(d);
    *done = err == IKB_OK || err == IKB_ERR_NOMEM;
    d->files.close(d->files.ctx, *done ? archive : d->file);
    if (*done) {
        memcpy(d->finished, key, sizeof(d->finished));
        if (err == IKB_OK) rdr_shelf_sweep(cfg, key, d->chapters);
        return err;
    }
    rd_source_ikb_free(&d->ikb.index);
    memset(&d->ikb, 0, sizeof(d->ikb));
    d->file = archive;
    d->size = size;
    d->io_err = CART_OK;
    rdr_shelf_discard(cfg, key);
    return IKB_OK;
}

static rdr_shelf_cfg_t shelf_cfg(rdr_doc_t *d)
{
    return (rdr_shelf_cfg_t){
        .files = d->files, .store = d->store, .dirs = d->dirs, .alloc = allocator(d),
        .urgent = urgent, .urgent_ctx = (void *)(uintptr_t)d->urgent
    };
}

static ikb_err_t open_epub(rdr_doc_t *d)
{
    const ikb_alloc_t alloc = allocator(d);
    const rdr_shelf_cfg_t cfg = shelf_cfg(d);
    const bool shelf = !d->copy && d->store.create && d->dirs.scan;
    char key[17];
    if (shelf) {
        rdr_zip_t zip;
        ikb_err_t err = rdr_zip_open(&zip, &d->io, &alloc);
        if (err == IKB_OK) rdr_shelf_key(&zip, d->size, key);
        rdr_zip_close(&zip);
        bool done = false;
        if (err == IKB_OK) err = open_finished(d, &cfg, key, &done);
        if (err == IKB_OK) memcpy(d->key, key, sizeof(d->key));
        if (err != IKB_OK || done) return err;
    }
    d->is_epub = true;
    ikb_err_t err = rdr_epub_open(&d->epub, &d->io, &alloc, &d->source);
    d->chapters = d->epub.chapters;
    d->toc_entries = d->epub.toc_count;
    d->prefix = d->epub.prefix;
    if (err == IKB_OK && shelf) {
        err = rdr_shelf_open(&d->shelf, &cfg, key, &d->epub, &d->source);
        d->shelved = true;
    }
    return err;
}

/* A book that came as it is goes by the sums its header has of everything. */
static void key_of_ikb(rdr_doc_t *d)
{
    const ikb_header_t *h = &d->ikb.book.hdr;
    const uint32_t all[6] = {(uint32_t)h->file_size, (uint32_t)(h->file_size >> 32), h->meta_crc32,
                             h->toc_crc32, h->index_crc32, h->header_crc32};
    rdr_key_text(rdr_hash(0u, all, sizeof(all)), d->key);
}

static void find_last_place(rdr_doc_t *d)
{
    if (!d->is_epub && d->key[0] == '\0') key_of_ikb(d);
    if (!rdr_place_load(&d->files, d->key, &d->place) || d->place.chapter >= d->chapters) {
        d->place = (cart_reader_loc_t){0u, 0u};
    }
    if (d->shelved) d->shelf.last = d->place.chapter; /* wanted first */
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
    d->io = (ikb_io_t){.read_at = read_at, .get_size = get_size, .ctx = d};
    const cart_err_t err = explain(d, rdr_epub_is(&d->io) ? open_epub(d) : open_ikb(d));
    if (err == CART_OK && !d->copy && d->store.create) find_last_place(d);
    return err;
}

static void end_session(rdr_doc_t *d)
{
    if (d->in_session) rd_session_close(&d->session);
    d->in_session = false;
}

void rdr_doc_close(rdr_doc_t *d)
{
    end_session(d);
    if (d->shelved) rdr_shelf_close(&d->shelf);
    if (d->is_epub) rdr_epub_close(&d->epub);
    else rd_source_ikb_free(&d->ikb.index);
    if (d->file) d->files.close(d->files.ctx, d->file);
    d->file = NULL;
    if (d->spoilt) { /* made again the next time */
        const rdr_shelf_cfg_t cfg = shelf_cfg(d);
        rdr_shelf_discard(&cfg, d->finished);
    }
}

bool rdr_doc_step(rdr_doc_t *d, bool *news)
{
    const rdr_step_t step = rdr_shelf_step(&d->shelf, d->last_try);
    d->last_try = step == RDR_STEP_ROOM && !d->in_session;
    *news = step == RDR_STEP_NEWS || step == RDR_STEP_MERGED || step == RDR_STEP_DONE;
    if (step == RDR_STEP_ROOM || step == RDR_STEP_MERGED) end_session(d); /* made again for the next page */
    (void)explain(d, IKB_OK);
    return step != RDR_STEP_DONE;
}

void rdr_doc_state(const rdr_doc_t *d, uint32_t chapter, cart_reader_state_t *out)
{
    *out = (cart_reader_state_t){.chapters = d->chapters, .ready = d->chapters, .parts = CART_READER_PARTS};
    if (!d->shelved) return;
    const uint8_t s = (uint8_t)atomic_load(&d->shelf.state[chapter]);
    out->ready = atomic_load(&d->shelf.ready);
    out->failed = atomic_load(&d->shelf.failed);
    out->parts = atomic_load(&d->shelf.parts);
    out->chapter = s == RDR_READY ? CART_READER_CHAPTER_READY
                 : s == RDR_FAILED ? CART_READER_CHAPTER_FAILED : CART_READER_CHAPTER_PENDING;
}

/* Straight from the archive: converts the file until the place turns up. */
static ikb_err_t find_place(rdr_epub_t *e, uint32_t toc, rdr_place_t *out)
{
    for (uint32_t k = e->toc[toc].chapter; e->place[toc].chapter == RDR_NONE; ++k) {
        rdr_chapter_t *c = NULL;
        ikc_reader_t reader;
        const ikb_err_t err = rdr_epub_chapter(e, k, &c, &reader);
        if (err == IKB_ERR_NOMEM || err == IKB_ERR_ABORTED || err == IKB_ERR_IO) return err;
        if (err == IKB_OK) rdr_html_close(c);
        if (e->place[toc].chapter == RDR_NONE && e->spine[k].part + 1u == e->spine[k].parts) {
            e->place[toc] = (rdr_place_t){e->toc[toc].chapter, 0u};
        }
    }
    *out = e->place[toc];
    return IKB_OK;
}

cart_err_t rdr_doc_locate(rdr_doc_t *d, cart_reader_loc_t *at)
{
    const uint32_t toc = at->offset - RDR_TOC_PLACE;
    if (!d->is_epub || at->offset < RDR_TOC_PLACE || toc >= d->toc_entries) return CART_OK;
    rdr_place_t place = {0};
    ikb_err_t err = d->shelved ? rdr_shelf_place(&d->shelf, toc, &place) : find_place(&d->epub, toc, &place);
    if (err == IKB_ERR_NOMEM && d->in_session) { /* the page before takes up the room */
        end_session(d);
        d->budget.refused = false;
        err = d->shelved ? rdr_shelf_place(&d->shelf, toc, &place) : find_place(&d->epub, toc, &place);
    }
    if (err == IKB_OK) *at = (cart_reader_loc_t){place.chapter, place.offset};
    return explain(d, err);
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
    end_session(d);
    const ikb_alloc_t alloc = allocator(d);
    rd_session_cfg_t cfg;
    rd_session_cfg_default(&cfg);
    cfg.source = &d->source;
    cfg.font = &d->font;
    cfg.image_decoder = &d->images;
    cfg.alloc = &alloc;
    cfg.layout_cfg = layout_cfg(d, v);
    const uint32_t uid = d->is_epub ? at.chapter : d->ikb.index.chapter_uids[at.chapter];
    const rd_position_t pos = {.chapter_uid = uid, .text_offset = at.offset};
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
    const uint32_t ch = s->cur.chapter_index, chapters = d->chapters;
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
    if (err == IKB_ERR_CRC || err == IKB_ERR_FORMAT) {
        d->spoilt = d->finished[0] != '\0';
        if (d->shelved && rdr_shelf_doubt(&d->shelf, at.chapter)) err = seek(d, v, at);
    }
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

/* Of an EPUB nobody knows how much text a chapter has before it was opened. Its
 * share of the book goes by the size of the markup. */
static uint32_t text_length(const rdr_doc_t *d, uint32_t chapter)
{
    const uint64_t size = d->prefix[chapter + 1u] - d->prefix[chapter];
    const uint32_t known = d->is_epub ? atomic_load_explicit(&d->epub.spine[chapter].length, memory_order_relaxed) : 0u;
    if (known != 0u) return known - 1u;
    return size > UINT32_MAX ? UINT32_MAX : (uint32_t)size;
}

/* The same for a chapter that may never have been opened: as dense as the others. */
static uint64_t likely_length(const rdr_doc_t *d, uint32_t chapter)
{
    uint64_t text = 0u, markup = 0u;
    if (!d->is_epub || atomic_load_explicit(&d->epub.spine[chapter].length, memory_order_relaxed) != 0u) {
        return text_length(d, chapter);
    }
    for (uint32_t i = 0u; i < d->chapters; ++i) {
        const uint32_t known = atomic_load_explicit(&d->epub.spine[i].length, memory_order_relaxed);
        if (known == 0u) continue;
        text += known - 1u;
        markup += d->epub.spine[i].bytes;
    }
    return markup != 0u ? d->epub.spine[chapter].bytes * text / markup : d->epub.spine[chapter].bytes;
}

cart_err_t rdr_doc_load(rdr_doc_t *d, uint32_t chapter, uint32_t *out_length)
{
    cart_err_t err = CART_OK;
    if (d->in_session) { /* else size and style of the first page are not known yet */
        const rdr_view_t v = d->laid_out;
        err = explain(d, seek(d, &v, (cart_reader_loc_t){chapter, 0u}));
    }
    *out_length = text_length(d, chapter);
    return err;
}

/* ---- Table of contents ---- */

typedef struct {
    const cart_reader_toc_req_t *q;
    cart_wr_t                   *w;
    cart_reader_toc_head_t      *head;
    const rdr_doc_t             *d;
} toc_t;

static uint8_t chapter_state(const rdr_doc_t *d, uint32_t chapter)
{
    ikb_chapter_entry_t e;
    cart_reader_state_t s;
    if (!d->is_epub) {
        const bool gone = ikb_get_chapter_entry(&d->ikb.book, chapter, &e) == IKB_OK && e.size == 0u;
        return gone ? CART_READER_CHAPTER_FAILED : CART_READER_CHAPTER_READY;
    }
    rdr_doc_state(d, chapter, &s);
    return s.chapter;
}

static bool toc_entry(uint32_t index, const ikb_toc_entry_t *e, const char *title, uint16_t len,
                      bool truncated, void *ctx)
{
    (void)truncated;
    toc_t *t = (toc_t *)ctx;
    if (index < t->q->offset) return true;
    if (t->head->count >= t->q->limit) return false;
    cart_reader_toc_t out = {
        .at = {e->chapter_index < t->d->chapters ? e->chapter_index : t->d->chapters - 1u, e->text_offset},
        .level = e->level
    };
    out.state = chapter_state(t->d, out.at.chapter);
    size_t n = len < sizeof(out.title) - 1u ? len : sizeof(out.title) - 1u;
    while (n > 0u && n < len && ((uint8_t)title[n] & 0xC0u) == 0x80u) --n; /* whole characters */
    if (cart_utf8_valid((const uint8_t *)title, n)) memcpy(out.title, title, n);
    cart_reader_toc_encode(t->w, &out);
    ++t->head->count;
    t->head->next_offset = index + 1u;
    return true;
}

static void epub_toc(const rdr_epub_t *e, toc_t *t)
{
    for (uint32_t i = t->q->offset; i < e->toc_count; ++i) {
        const rdr_toc_t *from = &e->toc[i];
        const ikb_toc_entry_t entry = {
            .chapter_index = from->chapter, .text_offset = from->id != 0u ? RDR_TOC_PLACE + i : 0u, .level = from->level
        };
        if (!toc_entry(i, &entry, e->titles + from->title, from->title_len, false, t)) return;
    }
}

cart_err_t rdr_doc_toc(rdr_doc_t *d, const cart_reader_toc_req_t *q, cart_wr_t *entries,
                       cart_reader_toc_head_t *head)
{
    *head = (cart_reader_toc_head_t){.next_offset = q->offset};
    toc_t t = {q, entries, head, d};
    ikb_err_t err = IKB_OK;
    if (d->is_epub) {
        epub_toc(&d->epub, &t);
    } else if (q->offset < d->toc_entries) {
        const ikb_alloc_t alloc = allocator(d);
        err = ikb_read_toc(&d->ikb.book, &alloc, toc_entry, &t);
        if (err == IKB_ERR_ABORTED && !atomic_load(&d->budget.cancelled)) err = IKB_OK; /* we had enough */
    }
    head->end = head->next_offset >= d->toc_entries;
    return explain(d, err);
}

/* ---- Progress ---- */

uint32_t rdr_doc_parts(const rdr_doc_t *d, const cart_reader_page_t *at)
{
    if ((at->flags & CART_READER_PAGE_LAST) != 0u) return CART_READER_PARTS;
    const uint32_t ch = at->start.chapter, length = text_length(d, ch);
    const uint64_t total = d->prefix[d->chapters], size = d->prefix[ch + 1u] - d->prefix[ch];
    if (total == 0u || length == 0u) return total == 0u ? 0u : (uint32_t)(d->prefix[ch] * CART_READER_PARTS / total);
    const uint64_t done = d->prefix[ch] + size * at->start.offset / length;
    return done >= total ? CART_READER_PARTS : (uint32_t)(done * CART_READER_PARTS / total);
}

cart_reader_loc_t rdr_doc_resolve(const rdr_doc_t *d, uint32_t parts)
{
    const uint64_t *prefix = d->prefix;
    const uint32_t n = d->chapters;
    if (parts >= CART_READER_PARTS) return (cart_reader_loc_t){n - 1u, UINT32_MAX};
    /* Rounded up, so that a page's own parts lead back to it and not before it. */
    const uint64_t want = (prefix[n] * parts + CART_READER_PARTS - 1u) / CART_READER_PARTS;
    uint32_t lo = 0u, hi = n; /* prefix[lo] <= want */
    while (hi - lo > 1u) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (prefix[mid] <= want) lo = mid;
        else hi = mid;
    }
    const uint64_t size = prefix[lo + 1u] - prefix[lo];
    if (size == 0u) return (cart_reader_loc_t){lo, 0u};
    return (cart_reader_loc_t){lo, (uint32_t)(((want - prefix[lo]) * likely_length(d, lo) + size - 1u) / size)};
}
