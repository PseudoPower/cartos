#include "rdr_priv.h"

#include "ikb/ikb_codec.h"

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
        if (err == IKB_OK) {
            rdr_shelf_key(&zip, d->size, key);
            d->left.book = rdr_book_id(&zip, d->size);
        }
        rdr_zip_close(&zip);
        bool done = false;
        if (err == IKB_OK) err = open_finished(d, &cfg, key, &done);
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

/* A book that came as it is goes by the size and the sums its header has. */
static uint64_t id_of_ikb(const ikb_header_t *h)
{
    const uint32_t all[6] = {(uint32_t)h->file_size, (uint32_t)(h->file_size >> 32), h->meta_crc32,
                             h->cover_crc32, h->toc_crc32, h->index_crc32};
    return rdr_hash(0u, all, sizeof(all));
}

uint32_t rdr_doc_uid(const rdr_doc_t *d, uint32_t chapter)
{
    if (d->is_remote) return d->remote.uid[chapter];
    return d->is_epub ? chapter : d->ikb.index.chapter_uids[chapter];
}

/* Which chapter it was; where in there is looked up with the first page. */
static void find_chapter(rdr_doc_t *d)
{
    const uint64_t book = d->left.book != 0u ? d->left.book : d->is_epub ? 0u : id_of_ikb(&d->ikb.book.hdr);
    d->marks.book = book;
    if (book == 0u) return;
    const cart_err_t err = rdr_place_load(&d->files, book, d->place_file, &d->left);
    if (err != CART_OK) { /* and what cannot be read now is not written over */
        d->left = d->now = (rdr_progress_t){.book = err == CART_ERR_NOT_FOUND ? book : 0u};
        return;
    }
    uint32_t ch = d->left.at.chapter;
    if (ch >= d->chapters || rdr_doc_uid(d, ch) != d->left.at.uid) {
        for (uint32_t i = 0u; i < d->chapters; ++i) {
            if (rdr_doc_uid(d, i) != d->left.at.uid) continue;
            ch = i;
            break;
        }
    }
    d->now = d->left;
    d->place = (cart_reader_loc_t){ch < d->chapters ? ch : d->chapters - 1u, RDR_LEFT_PLACE};
    if (d->shelved) d->shelf.last = d->place.chapter; /* wanted first */
}

/* Where the book was left, in one chapter. */
static ikb_err_t look_in(rdr_doc_t *d, uint32_t chapter, uint32_t near, uint32_t *offset, bool *found)
{
    const ikb_alloc_t alloc = allocator(d);
    const rdr_anchor_t *a = &d->left.at;
    ikc_reader_t reader;
    ikc_chapter_view_t v;
    void *owner = NULL;
    ikb_err_t err = d->source.open_chapter(d->source.ctx, chapter, &reader);
    if (err != IKB_OK) return err;
    err = ikc_load_meta_and_text(&reader, &alloc, &alloc, &owner, &v);
    if (err == IKB_OK) {
        *found = a->offset <= v.text_size && v.text_size == a->text_size && ikb_crc32(v.text, v.text_size) == a->text_crc;
        *offset = a->offset;
        /* A word or two can stand in any chapter. */
        if (!*found && (chapter == d->place.chapter || a->quote_len >= 12u)) {
            *found = rdr_anchor_find(a, v.text, v.text_size, near, offset);
        }
        alloc.free(alloc.ctx, owner);
    }
    if (d->source.close_chapter) d->source.close_chapter(d->source.ctx, chapter, &reader);
    return err;
}

/* The chapter itself, two on either side, or else about as far into the book. */
static ikb_err_t find_left_place(rdr_doc_t *d, cart_reader_loc_t *at)
{
    static const int8_t order[] = {0, -1, 1, -2, 2};
    const uint32_t home = d->place.chapter;
    for (uint32_t i = 0u; i < sizeof(order); ++i) {
        const int64_t k = (int64_t)home + order[i];
        if (k < 0 || k >= (int64_t)d->chapters) continue;
        uint32_t offset = 0u;
        bool found = false;
        const uint32_t near = order[i] == 0 ? d->left.at.offset : order[i] < 0 ? UINT32_MAX : 0u;
        const ikb_err_t err = look_in(d, (uint32_t)k, near, &offset, &found);
        if (err == IKB_ERR_NOMEM || err == IKB_ERR_ABORTED || err == IKB_ERR_IO) return err;
        if (!found) continue; /* or that chapter cannot be read */
        *at = (cart_reader_loc_t){(uint32_t)k, offset};
        return IKB_OK;
    }
    *at = rdr_doc_resolve(d, d->left.at.parts);
    return IKB_OK;
}

static bool on_meta(uint16_t tag, const uint8_t *val, uint16_t slice_len, uint16_t total_len, bool truncated, void *ctx)
{
    (void)total_len;
    (void)truncated;
    if (tag != IKB_META_LANG) return true;
    *(bool *)ctx = slice_len >= 2u && (val[0] | 0x20u) == 'e' && (val[1] | 0x20u) == 'n' &&
                   (slice_len == 2u || val[2] == '-' || val[2] == '_');
    return false;
}

/* A book that does not say its language is not taken for an English one. */
static bool is_english(rdr_doc_t *d)
{
    bool is = false;
    const ikb_alloc_t alloc = allocator(d);
    if (d->is_remote) is = d->remote.info.english;
    else if (d->is_epub) (void)on_meta(IKB_META_LANG, (const uint8_t *)d->epub.lang, (uint16_t)strlen(d->epub.lang), 0u, false, &is);
    else (void)ikb_read_meta(&d->ikb.book, &alloc, on_meta, &is);
    (void)explain(d, IKB_OK);
    return is;
}

/* Where the book begins, or where its own service has the reader. */
static void first_place(rdr_doc_t *d)
{
    const cart_book_t *b = &d->remote.info;
    if (d->is_remote && d->place.offset != RDR_LEFT_PLACE && b->chapter < d->chapters) {
        d->place = (cart_reader_loc_t){b->chapter, b->offset};
    }
}

static cart_err_t open_remote(rdr_doc_t *d, size_t name)
{
    const cart_err_t err = rdr_remote_open(d, name);
    d->budget.refused = false;
    if (err != CART_OK) return err;
    if (d->store.create) {
        d->left.book = rdr_hash(0u, d->remote.info.id, strlen(d->remote.info.id));
        find_chapter(d);
        rdr_marks_load(d);
    }
    first_place(d);
    rdr_dict_look(d->dict);
    d->english = is_english(d);
    return CART_OK;
}

cart_err_t rdr_doc_open(rdr_doc_t *d)
{
    size_t name;
    if (rdr_remote_is(d, &name)) return open_remote(d, name);
    if (!d->copy) {
        const cart_err_t err = d->files.open(d->files.ctx, (const char *)d->uri, d->uri_len, &d->file, &d->size);
        if (err != CART_OK) {
            d->file = NULL;
            return err;
        }
    }
    d->io = (ikb_io_t){.read_at = read_at, .get_size = get_size, .ctx = d};
    const cart_err_t err = explain(d, rdr_epub_is(&d->io) ? open_epub(d) : open_ikb(d));
    if (err == CART_OK && !d->copy && d->store.create) {
        find_chapter(d);
        rdr_marks_load(d); /* without them the book is still a book */
    }
    if (err == CART_OK) {
        rdr_dict_look(d->dict);
        d->english = is_english(d);
    }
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
    rdr_marks_free(d);
    if (d->shelved) rdr_shelf_close(&d->shelf);
    if (d->is_remote) rdr_remote_close(d);
    else if (d->is_epub) rdr_epub_close(&d->epub);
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

static ikb_err_t locate(rdr_doc_t *d, uint32_t toc, cart_reader_loc_t *at)
{
    if (toc == RDR_NONE) return find_left_place(d, at);
    rdr_place_t place = {0};
    const ikb_err_t err = d->shelved ? rdr_shelf_place(&d->shelf, toc, &place) : find_place(&d->epub, toc, &place);
    if (err == IKB_OK) *at = (cart_reader_loc_t){place.chapter, place.offset};
    return err;
}

cart_err_t rdr_doc_locate(rdr_doc_t *d, cart_reader_loc_t *at)
{
    const bool left = at->offset == RDR_LEFT_PLACE && d->place.offset == RDR_LEFT_PLACE;
    const uint32_t toc = left ? RDR_NONE : at->offset - RDR_TOC_PLACE;
    if (!left && (!d->is_epub || at->offset < RDR_TOC_PLACE || toc >= d->toc_entries)) return CART_OK;
    ikb_err_t err = locate(d, toc, at);
    if (err == IKB_ERR_NOMEM && d->in_session) { /* the page before takes up the room */
        end_session(d);
        d->budget.refused = false;
        err = locate(d, toc, at);
    }
    return explain(d, err);
}

/* ---- Layout ---- */

bool rdr_view_same(const rdr_view_t *a, const rdr_view_t *b)
{
    return a->width == b->width && a->height == b->height && cart_reader_style_same(&a->style, &b->style);
}

/* Room for four characters and two lines. */
bool rdr_view_ok(const rdr_view_t *v)
{
    const uint32_t line = (uint32_t)v->style.font_px * v->style.line_percent / 100u;
    return v->width <= INT16_MAX && v->height <= INT16_MAX &&
           2u * (uint32_t)v->style.margin_x + 4u * v->style.font_px <= v->width &&
           2u * (uint32_t)v->style.margin_y + 2u * line <= v->height;
}

bool rdr_doc_glosses(rdr_doc_t *d, const rdr_view_t *v)
{
    return v->style.vocabulary != 0u && d->english && rdr_dict_load(d->dict) == CART_OK;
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
    static const int16_t gaps[] = {-1, 0, 90, 130}; /* per cent of the font, -1 = about 75 */
    const int16_t gap_percent = gaps[v->style.gap];
    c.para_gap = gap_percent < 0 ? -1 : (int16_t)((uint32_t)gap_percent * v->style.font_px / 100u);
    if (v->style.flush) c.indent_em = 0u;
    if (v->style.no_pictures) c.image_mode = (uint8_t)RD_IMAGE_HIDDEN;
    const rd_text_style_t body = {.size_px = v->style.font_px};
    const int32_t gap = (int32_t)((uint32_t)v->style.font_px * v->style.line_percent / 100u) -
                        d->font.resolve(d->font.ctx, &body)->line_height;
    c.line_gap = (int16_t)(gap > 0 ? gap : 0); /* negative would mean automatic */
    if (rdr_doc_glosses(d, v)) c.line_gap = (int16_t)(c.line_gap + rdr_gloss_px(v->style.font_px));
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
    const rd_position_t pos = {.chapter_uid = rdr_doc_uid(d, at.chapter), .text_offset = at.offset};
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

/* Of the chapter in the session. Its sum is made once. */
static rdr_text_t text_of(rdr_doc_t *d)
{
    const rd_session_t *s = &d->session;
    const uint32_t ch = s->cur.chapter_index, size = s->cur.missing ? 0u : s->cur.view.text_size;
    const char *text = s->cur.missing ? NULL : s->cur.view.text;
    if (d->summed != ch + 1u || size == 0u) d->sum = ikb_crc32(text, size);
    d->summed = size != 0u ? ch + 1u : 0u;
    return (rdr_text_t){.text = text, .size = size, .crc = d->sum, .chapter = ch};
}

/* A page that starts where its neighbour does could never be reached or left by
 * location. Such pages are passed over so that turning always makes progress. */
static void describe(rdr_doc_t *d, rdr_page_t *page)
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

    const rdr_text_t t = text_of(d);
    page->anchor = (rdr_anchor_t){
        .uid = rdr_doc_uid(d, ch), .chapter = ch, .text_size = t.size, .text_crc = t.crc, .parts = rdr_doc_parts(d, m)
    };
    rdr_anchor_set(&page->anchor, t.text, t.size, start);
}

/* Of the session, from 1. */
static uint32_t at_chapter(const rdr_doc_t *d) { return d->session.cur.chapter_index + 1u; }

cart_err_t rdr_doc_draw(rdr_doc_t *d, const rdr_view_t *v, cart_reader_loc_t at, rdr_page_t *page)
{
    page->drawn = false;
    if (d->is_remote) {
        const cart_err_t there = rdr_remote_there(d, at.chapter);
        if (there != CART_OK) return there;
    }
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
        if (d->is_remote) rdr_remote_length(d, at_chapter(d) - 1u, d->session.cur.missing ? 0u : d->session.cur.view.text_size);
        describe(d, page);
        page->view = *v;
        if (d->settled != at_chapter(d)) {
            const rdr_text_t t = text_of(d);
            if (t.size != 0u) rdr_marks_settle(d, &t);
            d->settled = at_chapter(d);
        }
        if (d->is_remote) {
            const rdr_text_t t = text_of(d);
            rdr_remote_marks(d, &t);
        }
        rdr_paint(d, page);
        page->drawn = true;
    }
    return explain(d, err);
}

bool rdr_doc_fresh(const rdr_doc_t *d, const rdr_page_t *page)
{
    const bool on = d->sel.chapter == page->meta.start.chapter && d->sel.from <= page->last && d->sel.to > page->from;
    if (page->view.style.vocabulary != 0u && page->words != d->dict->rev) return false;
    if (d->is_remote && page->others != rdr_remote_rev(d)) return false;
    return page->rev == d->marks.rev && page->sel_from == (on ? d->sel.from : 0u) && page->sel_to == (on ? d->sel.to : 0u);
}

/* ---- Selection ---- */

/* Letters that belong together: of a Latin word, say. Everything else stands alone. */
static bool in_word(const char *text, uint32_t size, uint32_t at, bool hyphen)
{
    const uint8_t c = (uint8_t)text[at];
    if (c < 0x80u) {
        const bool letter = (c >= '0' && c <= '9') || ((c | 0x20u) >= 'a' && (c | 0x20u) <= 'z');
        const bool joins = (c == '\'' || (c == '-' && hyphen)) && at > 0u && at + 1u < size;
        return letter || (joins && in_word(text, size, at - 1u, hyphen) && (((uint8_t)text[at + 1u] | 0x20u) >= 'a') &&
                          (((uint8_t)text[at + 1u] | 0x20u) <= 'z'));
    }
    if (c == 0xE2u && at + 2u < size) { /* the curved apostrophe */
        return (uint8_t)text[at + 1u] == 0x80u && (uint8_t)text[at + 2u] == 0x99u && at > 0u && at + 3u < size &&
               ((uint8_t)text[at - 1u] | 0x20u) >= 'a' && ((uint8_t)text[at - 1u] | 0x20u) <= 'z' &&
               ((uint8_t)text[at + 3u] | 0x20u) >= 'a' && ((uint8_t)text[at + 3u] | 0x20u) <= 'z';
    }
    return c >= 0xC3u && c <= 0xD4u; /* Latin with accents, Greek, Cyrillic */
}

bool rdr_is_letter(const char *text, uint32_t size, uint32_t at) { return in_word(text, size, at, false); }

static uint32_t after(const char *text, uint32_t size, uint32_t at)
{
    do ++at;
    while (at < size && ((uint8_t)text[at] & 0xC0u) == 0x80u);
    return at;
}
static uint32_t ahead_of(const char *text, uint32_t at)
{
    do --at;
    while (at > 0u && ((uint8_t)text[at] & 0xC0u) == 0x80u);
    return at;
}

void rdr_word_at(const char *text, uint32_t size, uint32_t at, bool hyphen, uint32_t *from, uint32_t *to)
{
    *from = at;
    *to = after(text, size, at);
    if (!in_word(text, size, at, hyphen)) return;
    while (*from > 0u && in_word(text, size, ahead_of(text, *from), hyphen)) *from = ahead_of(text, *from);
    while (*to < size && in_word(text, size, *to, hyphen)) *to = after(text, size, *to);
}
static void word_at(const rdr_text_t *t, uint32_t at, uint32_t *from, uint32_t *to)
{
    rdr_word_at(t->text, t->size, at, true, from, to);
}

/* The topmost is the one made last. */
static uint32_t mark_at(const rdr_doc_t *d, uint32_t chapter, uint32_t offset)
{
    for (uint32_t i = d->marks.count; i-- > 0u;) {
        const rdr_mark_t *k = &d->marks.mark[i];
        if ((k->flags & (RDR_MARK_DEAD | RDR_MARK_PLACED)) != RDR_MARK_PLACED || k->chapter != chapter) continue;
        if (offset >= k->offset && offset - k->offset < k->length) return i + 1u;
    }
    return 0u;
}

static void select_at(rdr_doc_t *d, const rdr_text_t *t, cart_reader_select_t how, const rdr_hit_t *hit)
{
    uint32_t from, to;
    word_at(t, hit->offset, &from, &to);
    const bool none = d->sel.from == d->sel.to || d->sel.chapter != t->chapter;
    if (how == CART_READER_SELECT_WORD || none) {
        d->sel.chapter = t->chapter;
        d->sel.from = d->sel.fixed_from = from;
        d->sel.to = d->sel.fixed_to = to;
    } else if (how == CART_READER_SELECT_GRAB) {
        const uint32_t to_start = from > d->sel.from ? from - d->sel.from : d->sel.from - from;
        const uint32_t to_end = to > d->sel.to ? to - d->sel.to : d->sel.to - to;
        if (to_start < to_end) word_at(t, ahead_of(t->text, d->sel.to), &d->sel.fixed_from, &d->sel.fixed_to);
        else word_at(t, d->sel.from, &d->sel.fixed_from, &d->sel.fixed_to);
        if (d->sel.fixed_from < d->sel.from) d->sel.fixed_from = d->sel.from;
        if (d->sel.fixed_to > d->sel.to) d->sel.fixed_to = d->sel.to;
    } else {
        d->sel.from = from < d->sel.fixed_from ? from : d->sel.fixed_from;
        d->sel.to = to > d->sel.fixed_to ? to : d->sel.fixed_to;
    }
}

/* A dictionary might have it. */
static bool is_word(const rdr_doc_t *d, const rdr_text_t *t, uint32_t from, uint32_t length)
{
    bool letter = false;
    for (uint32_t i = from; length <= RDR_ENTRY_MAX && i < from + length && !letter; ++i) {
        letter = ((uint8_t)t->text[i] | 0x20u) >= 'a' && ((uint8_t)t->text[i] | 0x20u) <= 'z';
    }
    return letter && rdr_dict_there(d->dict);
}

static cart_err_t ask_for(rdr_doc_t *d, const rdr_view_t *v, const cart_reader_lookup_t *q, rdr_ask_t *out)
{
    if (!rdr_dict_there(d->dict)) return CART_ERR_NOT_FOUND;
    const ikb_err_t err = seek(d, v, q->at);
    if (err != IKB_OK) return explain(d, err);
    *out = (rdr_ask_t){
        .t = text_of(d), .book = (uintptr_t)d, .at = q->at, .length = q->length, .vocabulary = v->style.vocabulary
    };
    return q->at.offset > out->t.size || q->length > out->t.size - q->at.offset ? CART_ERR_INVALID : CART_OK;
}

cart_err_t rdr_doc_lookup(rdr_doc_t *d, const rdr_view_t *v, const cart_reader_lookup_t *q, cart_reader_word_t *head,
                          cart_wr_t *text)
{
    rdr_ask_t a;
    const cart_err_t err = ask_for(d, v, q, &a);
    return err != CART_OK ? err : rdr_dict_lookup(d->dict, &a, q->index, head, text);
}

/* ---- Where a word was met ---- */

static bool is_space(char c) { return c == ' ' || c == '\t'; }

/* A sentence ends with what comes before this. "Mr." and "J." do not end one. */
static bool is_end(const char *s, uint32_t at)
{
    while (at > 0u && (s[at - 1u] == '"' || s[at - 1u] == '\'' || s[at - 1u] == ')')) --at;
    while (at >= 3u && (memcmp(s + at - 3u, "\xE2\x80\x9D", 3u) == 0 || memcmp(s + at - 3u, "\xE2\x80\x99", 3u) == 0)) at -= 3u;
    if (at == 0u) return false;
    if (s[at - 1u] == '!' || s[at - 1u] == '?') return true;
    if (s[at - 1u] != '.') return false;
    uint32_t from = at - 1u;
    while (from > 0u && ((uint8_t)s[from - 1u] | 0x20u) >= 'a' && ((uint8_t)s[from - 1u] | 0x20u) <= 'z') --from;
    return at - 1u - from > 3u || from == at - 1u || s[from] > 'Z';
}

static cart_rd_t sentence_of(const rdr_text_t *t, uint32_t from, uint32_t to)
{
    enum { MOST = 256u, AHEAD = 100u };
    const char *s = t->text;
    uint32_t a = from, b = to;
    while (a > 0u && s[a - 1u] != '\n' && !(is_space(s[a - 1u]) && is_end(s, a - 1u))) --a;
    while (b < t->size && s[b] != '\n' && !(is_space(s[b]) && is_end(s, b))) ++b;
    if (b - a > MOST && from - a > AHEAD) {
        a = to - from + AHEAD < MOST ? from - AHEAD : from;
        while (a < from && !is_space(s[a - 1u])) ++a;
    }
    if (b - a > MOST) {
        b = a + MOST;
        uint32_t whole = b;
        while (whole > to && !is_space(s[whole])) --whole;
        if (whole > to) b = whole;
        while (b > a && ((uint8_t)s[b] & 0xC0u) == 0x80u) --b;
    }
    while (a < from && is_space(s[a])) ++a;
    return cart_rd_init((const uint8_t *)s + a, b - a);
}

static bool on_title(uint16_t tag, const uint8_t *val, uint16_t slice_len, uint16_t total_len, bool truncated, void *ctx)
{
    cart_rd_t *to = (cart_rd_t *)ctx;
    (void)total_len;
    (void)truncated;
    if (tag != IKB_META_TITLE) return true;
    size_t n = slice_len < to->len ? slice_len : to->len;
    while (n > 0u && n < slice_len && (val[n] & 0xC0u) == 0x80u) --n;
    if (cart_utf8_valid(val, n)) memcpy((void *)(uintptr_t)to->buf, val, n);
    return false;
}

static void title_of(rdr_doc_t *d, char *out, size_t cap)
{
    cart_rd_t to = cart_rd_init((const uint8_t *)out, cap - 1u);
    const ikb_alloc_t alloc = allocator(d);
    memset(out, 0, cap);
    if (d->is_remote || d->is_epub) {
        const char *title = d->is_remote ? d->remote.info.title : d->epub.title;
        (void)on_title(IKB_META_TITLE, (const uint8_t *)title, (uint16_t)strlen(title), 0u, false, &to);
    } else {
        (void)ikb_read_meta(&d->ikb.book, &alloc, on_title, &to);
        (void)explain(d, IKB_OK);
    }
}

rdr_anchor_t rdr_doc_anchor(rdr_doc_t *d, const rdr_text_t *t, uint32_t offset)
{
    const cart_reader_page_t at = {.start = {t->chapter, offset}};
    rdr_anchor_t a = {
        .uid = rdr_doc_uid(d, t->chapter), .chapter = t->chapter, .text_size = t->size, .text_crc = t->crc,
        .parts = rdr_doc_parts(d, &at)
    };
    rdr_anchor_set(&a, t->text, t->size, offset);
    return a;
}

cart_err_t rdr_doc_mark_word(rdr_doc_t *d, const rdr_writer_t *by, const rdr_view_t *v, const cart_reader_lookup_t *q)
{
    rdr_ask_t a;
    const rdr_sense_t *e = NULL;
    cart_err_t err = ask_for(d, v, q, &a);
    if (err == CART_OK) err = rdr_dict_entry(d->dict, &a, q->index, &e);
    if (err != CART_OK) return err;
    rdr_told_t *told = &d->dict->scratch.told;
    *told = (rdr_told_t){.book = d->marks.book};
    rdr_anchor_t at = rdr_doc_anchor(d, &a.t, e->from);
    at.quote_len = 0u; /* the sentence is there */
    cart_wr_t w = cart_wr_init(told->position, sizeof(told->position));
    rdr_anchor_encode(&w, &at);
    told->position_len = (uint32_t)w.len;
    told->sentence = sentence_of(&a.t, e->from, e->to);
    told->surface = cart_rd_init((const uint8_t *)a.t.text + e->from, e->to - e->from);
    title_of(d, told->title, sizeof(told->title));
    return rdr_dict_mark(d->dict, by, e, q->state, told);
}

/* The word below the point, if it has a gloss, or had one with more room. */
static uint32_t glossed_at(rdr_doc_t *d, const rdr_view_t *v, const rdr_text_t *t, uint32_t at, uint32_t *from)
{
    uint32_t to;
    if (!rdr_doc_glosses(d, v)) return 0u;
    return rdr_dict_glossed(d->dict, t, at, v->style.vocabulary, from, &to) ? to - *from : 0u;
}

cart_err_t rdr_doc_select(rdr_doc_t *d, const rdr_view_t *v, cart_reader_loc_t at, cart_reader_select_t how,
                          int16_t x, int16_t y, cart_reader_selection_t *out)
{
    *out = (cart_reader_selection_t){.at = at};
    if (how == CART_READER_SELECT_CLEAR) {
        d->sel.from = d->sel.to = 0u;
        return CART_OK;
    }
    const ikb_err_t err = seek(d, v, at);
    if (err != IKB_OK) return explain(d, err);
    const rdr_text_t t = text_of(d);
    const rdr_hit_t hit = t.size != 0u ? rdr_hit(d, x, y) : (rdr_hit_t){0};
    if (how == CART_READER_SELECT_LOOK) {
        out->mark = hit.exact ? mark_at(d, t.chapter, hit.offset) : 0u;
        const rdr_mark_t *k = out->mark != 0u ? &d->marks.mark[out->mark - 1u] : NULL;
        if (k) {
            out->style = k->style;
            out->at.offset = k->offset;
            out->length = k->length;
        } else if (hit.exact) {
            uint32_t from = 0u;
            out->length = glossed_at(d, v, &t, hit.offset, &from);
            if (out->length != 0u) out->at.offset = from;
            const cart_book_mark_t *other = out->length == 0u ? rdr_remote_mark_at(d, t.chapter, hit.offset) : NULL;
            if (other) {
                *out = (cart_reader_selection_t){
                    .at = {t.chapter, other->offset}, .length = other->length, .mark = other->handle,
                    .flags = CART_READER_SELECTION_OTHERS
                };
            }
        }
        if (out->length == 0u) return CART_OK;
    } else {
        if (how == CART_READER_SELECT_WORD) d->sel.from = d->sel.to = 0u;
        if (hit.length != 0u && (hit.exact || how != CART_READER_SELECT_WORD)) select_at(d, &t, how, &hit);
        if (d->sel.chapter != t.chapter || d->sel.from == d->sel.to) return CART_OK;
        out->at.offset = d->sel.from;
        out->length = d->sel.to - d->sel.from;
    }
    if (out->mark == 0u && is_word(d, &t, out->at.offset, out->length)) out->flags |= CART_READER_SELECTION_WORD;
    rdr_extent(d, out->at.offset, out->at.offset + out->length, &out->top, &out->bottom);
    return CART_OK;
}

cart_err_t rdr_doc_mark(rdr_doc_t *d, const rdr_writer_t *by, const cart_reader_mark_req_t *q, uint32_t *out_mark)
{
    *out_mark = q->mark;
    if (q->mark != 0u) return rdr_marks_change(d, by, q);
    if (d->sel.from == d->sel.to) return CART_ERR_INVALID;
    if (!d->in_session) return CART_ERR_INVALID;
    const rdr_view_t v = d->laid_out;
    const ikb_err_t err = seek(d, &v, (cart_reader_loc_t){d->sel.chapter, d->sel.from});
    if (err != IKB_OK) return explain(d, err);
    const rdr_text_t t = text_of(d);
    const cart_err_t done = rdr_marks_add(d, by, &t, d->sel.from, d->sel.to - d->sel.from, q, out_mark);
    if (done == CART_OK) d->sel.from = d->sel.to = 0u;
    return done;
}

/* On the page that starts here: one, or none any more. */
cart_err_t rdr_doc_bookmark(rdr_doc_t *d, const rdr_writer_t *by, const rdr_view_t *v, cart_reader_loc_t at, bool on)
{
    static const cart_reader_mark_req_t plain = {.note_len = CART_READER_KEEP};
    const ikb_err_t err = seek(d, v, at);
    if (err != IKB_OK) return explain(d, err);
    const rd_session_t *s = &d->session;
    const rdr_text_t t = text_of(d);
    if (t.size == 0u) return CART_ERR_INVALID;
    const uint32_t end = s->cur_page + 1u < s->cur.layout.page_count ? rd_layout_page_offset(&s->cur.layout, s->cur_page + 1u)
                                                                    : UINT32_MAX;
    bool there = false;
    for (uint32_t i = 0u; i < d->marks.count; ++i) {
        const rdr_mark_t *k = &d->marks.mark[i];
        if ((k->flags & (RDR_MARK_DEAD | RDR_MARK_PLACED)) != RDR_MARK_PLACED || k->length != 0u) continue;
        if (k->chapter != at.chapter || k->offset < at.offset || k->offset >= end) continue;
        there = true;
        const cart_err_t gone = on ? CART_OK : rdr_marks_remove(d, by, i + 1u);
        if (gone != CART_OK) return gone;
    }
    uint32_t mark;
    /* A page may begin with nothing but the end of the chapter before it. */
    const uint32_t from = at.offset < t.size ? at.offset : ahead_of(t.text, t.size);
    return on && !there ? rdr_marks_add(d, by, &t, from, 0u, &plain, &mark) : CART_OK;
}

/* Of an EPUB nobody knows how much text a chapter has before it was opened. Its
 * share of the book goes by the size of the markup. */
static uint32_t text_length(const rdr_doc_t *d, uint32_t chapter)
{
    const uint64_t size = d->prefix[chapter + 1u] - d->prefix[chapter];
    const atomic_uint *at = d->is_epub ? &d->epub.spine[chapter].length : d->is_remote ? &d->remote.length[chapter] : NULL;
    const uint32_t known = at ? atomic_load_explicit(at, memory_order_relaxed) : 0u;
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
    cart_err_t err = d->is_remote ? rdr_remote_there(d, chapter) : CART_OK;
    if (err != CART_OK) return err;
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
    rdr_doc_t                   *d;
} toc_t;

static uint8_t chapter_state(rdr_doc_t *d, uint32_t chapter)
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

static void remote_toc(toc_t *t)
{
    for (uint32_t i = t->q->offset; i < t->d->chapters && t->head->count < t->q->limit; ++i) {
        const cart_book_chapter_t *c = rdr_remote_chapter(t->d, i);
        cart_reader_toc_t out = {
            .at = {i, 0u}, .level = c->level,
            .state = c->there ? CART_READER_CHAPTER_READY : CART_READER_CHAPTER_PENDING
        };
        memcpy(out.title, c->title, sizeof(out.title));
        cart_reader_toc_encode(t->w, &out);
        ++t->head->count;
        t->head->next_offset = i + 1u;
    }
}

cart_err_t rdr_doc_toc(rdr_doc_t *d, const cart_reader_toc_req_t *q, cart_wr_t *entries,
                       cart_reader_toc_head_t *head)
{
    *head = (cart_reader_toc_head_t){.next_offset = q->offset};
    toc_t t = {q, entries, head, d};
    ikb_err_t err = IKB_OK;
    if (d->is_remote) {
        remote_toc(&t);
    } else if (d->is_epub) {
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
