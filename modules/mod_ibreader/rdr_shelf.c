#include "rdr_shelf.h"

#include <string.h>

/* One more whenever a chapter would come out differently. */
#define VERSION     1u
#define BUF_BYTES   (32u * 1024u)
#define COVER_BYTES (256u * 1024u)
#define PARTS       10000u
#define MERGE_PARTS 1000u /* of them for putting the chapters together */
#define SWEEP       8u    /* chapters removed at a time */
#define REMAKE      3u    /* then the card is to blame */
#define NAMES       512u

static const char part_tmp[] = "part.tmp", book_tmp[] = "book.tmp";

/* ---- Names ---- */

static size_t join(char path[RDR_SHELF_PATH], const char *key, const char *name)
{
    const size_t dir = sizeof(RDR_SHELF_DIR) - 1u, k = strlen(key), n = strlen(name);
    memcpy(path, RDR_SHELF_DIR, dir);
    memcpy(path + dir, key, k);
    memcpy(path + dir + k, name, n + 1u);
    return dir + k + n;
}

size_t rdr_shelf_book(const char *key, char path[RDR_SHELF_PATH]) { return join(path, key, ".ikb"); }

static size_t part_path(const char *key, uint32_t chapter, const char *ending, char path[RDR_SHELF_PATH])
{
    char name[] = "/00000.xxx";
    for (uint32_t i = 5u; i > 0u; --i, chapter /= 10u) name[i] = (char)('0' + chapter % 10u);
    memcpy(name + 7, ending, 3u);
    return join(path, key, name);
}

static size_t file_path(const char *key, const char *file, char path[RDR_SHELF_PATH])
{
    char name[16] = "/";
    memcpy(name + 1, file, strlen(file) + 1u);
    return join(path, key, name);
}

void rdr_key_text(uint64_t hash, char key[RDR_KEY])
{
    for (uint32_t i = 0u; i < 16u; ++i) key[i] = "0123456789abcdef"[hash >> (60u - 4u * i) & 15u];
    key[16] = '\0';
}

static uint64_t hash_of(uint64_t h, const rdr_zip_t *zip, uint64_t size)
{
    const uint32_t all[2] = {(uint32_t)size, (uint32_t)(size >> 32)};
    h = rdr_hash(h, all, sizeof(all));
    for (uint32_t i = 0u; i < zip->count; ++i) {
        const rdr_entry_t *e = &zip->entry[i];
        const uint32_t one[6] = {(uint32_t)e->name, (uint32_t)(e->name >> 32), e->size, e->packed, e->crc, e->method};
        h = rdr_hash(h, one, sizeof(one));
    }
    return h;
}

uint64_t rdr_book_id(const rdr_zip_t *zip, uint64_t size) { return hash_of(0u, zip, size); }

void rdr_shelf_key(const rdr_zip_t *zip, uint64_t size, char key[RDR_KEY])
{
    const uint32_t version = VERSION;
    rdr_key_text(hash_of(rdr_hash(0u, &version, sizeof(version)), zip, size), key);
}

static void remove_file(const rdr_shelf_cfg_t *c, const char *path, size_t len)
{
    (void)c->store.remove(c->store.ctx, path, len);
}

static void remove_part(const rdr_shelf_cfg_t *c, const char *key, uint32_t chapter)
{
    char path[RDR_SHELF_PATH];
    remove_file(c, path, part_path(key, chapter, "ikc", path));
    remove_file(c, path, part_path(key, chapter, "loc", path));
}

static void remove_dir(const rdr_shelf_cfg_t *c, const char *key)
{
    char path[RDR_SHELF_PATH];
    remove_file(c, path, file_path(key, part_tmp, path));
    remove_file(c, path, file_path(key, book_tmp, path));
    remove_file(c, path, join(path, key, ""));
}

void rdr_shelf_discard(const rdr_shelf_cfg_t *cfg, const char *key)
{
    char path[RDR_SHELF_PATH];
    remove_file(cfg, path, rdr_shelf_book(key, path));
}

static bool any(void *to, const char *name, bool is_dir)
{
    (void)name;
    (void)is_dir;
    *(bool *)to = true;
    return false;
}

void rdr_shelf_sweep(const rdr_shelf_cfg_t *cfg, const char *key, uint32_t chapters)
{
    char path[RDR_SHELF_PATH];
    bool found = false;
    if (cfg->dirs.scan(cfg->dirs.ctx, path, join(path, key, ""), any, &found) != CART_OK) return;
    for (uint32_t i = 0u; found && i < chapters; ++i) remove_part(cfg, key, i);
    remove_dir(cfg, key);
}

/* ---- State ---- */

static uint8_t state_of(const rdr_shelf_t *s, uint32_t chapter)
{
    return (uint8_t)atomic_load_explicit(&s->state[chapter], memory_order_relaxed);
}

static void show_progress(rdr_shelf_t *s, uint32_t merged)
{
    const uint64_t total = s->epub->prefix[s->epub->chapters];
    const uint64_t done = total != 0u ? s->converted * (PARTS - MERGE_PARTS) / total : 0u;
    atomic_store(&s->parts, (uint32_t)done + (uint32_t)((uint64_t)merged * (MERGE_PARTS - 1u) / s->epub->chapters));
}

static void set_state(rdr_shelf_t *s, uint32_t chapter, uint8_t state)
{
    const uint8_t old = state_of(s, chapter);
    if (old == state) return;
    if (old == RDR_READY) atomic_fetch_sub(&s->ready, 1u);
    if (old == RDR_FAILED) atomic_fetch_sub(&s->failed, 1u);
    if (state == RDR_READY) atomic_fetch_add(&s->ready, 1u);
    if (state == RDR_FAILED) atomic_fetch_add(&s->failed, 1u);
    if (old == RDR_PENDING) s->converted += s->epub->spine[chapter].bytes;
    if (state == RDR_PENDING) s->converted -= s->epub->spine[chapter].bytes;
    atomic_store(&s->state[chapter], state);
    show_progress(s, 0u);
}

bool rdr_shelf_yields(const rdr_shelf_t *s) { return s->yields && s->cfg.urgent && s->cfg.urgent(s->cfg.urgent_ctx); }

/* ---- Writing ---- */

static ikb_err_t from_card(cart_err_t err)
{
    return err == CART_OK ? IKB_OK : err == CART_ERR_NOMEM ? IKB_ERR_NOMEM : IKB_ERR_IO;
}

static ikb_err_t flush(rdr_shelf_t *s)
{
    if (s->fill == 0u) return IKB_OK;
    const cart_err_t err = s->cfg.store.write_at(s->cfg.store.ctx, s->out, s->fill_at, s->buf, s->fill);
    s->fill_at += s->fill;
    s->fill = 0u;
    return from_card(err);
}

/* Small pieces, nearly all of them one after the other. */
static ikb_err_t write_at(void *ctx, uint64_t offset, const void *src, size_t n)
{
    rdr_shelf_t *s = (rdr_shelf_t *)ctx;
    const uint8_t *p = (const uint8_t *)src;
    if (offset != s->fill_at + s->fill) {
        const ikb_err_t err = flush(s);
        if (err != IKB_OK) return err;
        s->fill_at = offset;
    }
    while (n != 0u) {
        size_t part = BUF_BYTES - s->fill;
        if (part > n) part = n;
        memcpy(s->buf + s->fill, p, part);
        s->fill += part;
        p += part;
        n -= part;
        const ikb_err_t err = s->fill == BUF_BYTES ? flush(s) : IKB_OK;
        if (err != IKB_OK) return err;
    }
    return IKB_OK;
}

static ikb_err_t create(rdr_shelf_t *s, const char *name)
{
    if (!s->buf) s->buf = (uint8_t *)s->cfg.alloc.alloc(s->cfg.alloc.ctx, BUF_BYTES);
    if (!s->buf) return IKB_ERR_NOMEM;
    char path[RDR_SHELF_PATH];
    s->fill = 0u;
    s->fill_at = 0u;
    const cart_err_t err = s->cfg.store.create(s->cfg.store.ctx, path, file_path(s->key, name, path), &s->out);
    if (err != CART_OK) s->out = NULL;
    return from_card(err);
}

/* Under its name if len is not 0. */
static ikb_err_t finish(rdr_shelf_t *s, const char *path, size_t len)
{
    if (!s->out) return IKB_OK;
    const ikb_err_t err = len != 0u ? flush(s) : IKB_OK;
    void *file = s->out;
    s->out = NULL;
    s->fill = 0u;
    const bool keep = len != 0u && err == IKB_OK;
    const cart_err_t end = s->cfg.store.finish(s->cfg.store.ctx, file, keep ? path : NULL, keep ? len : 0u);
    return err != IKB_OK ? err : from_card(end);
}

/* ---- Places the contents lead to ----
 * Pairs of entry and offset, and a hash of them all. */

static void put32(uint8_t *p, uint32_t v)
{
    for (uint32_t i = 0u; i < 4u; ++i) p[i] = (uint8_t)(v >> 8u * i);
}

static uint32_t get32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static ikb_err_t write_places(rdr_shelf_t *s, uint32_t chapter)
{
    const rdr_epub_t *e = s->epub;
    uint64_t at = 0u, hash = 0u;
    ikb_err_t err = IKB_OK;
    uint8_t pair[8];
    for (uint32_t i = 0u; i < e->toc_count && err == IKB_OK; ++i) {
        if (e->toc[i].id == 0u || e->place[i].chapter != chapter) continue;
        if (!s->out) err = create(s, part_tmp);
        put32(pair, i);
        put32(pair + 4, e->place[i].offset);
        hash = rdr_hash(hash, pair, sizeof(pair));
        if (err == IKB_OK) err = write_at(s, at, pair, sizeof(pair));
        at += sizeof(pair);
    }
    if (at == 0u) return IKB_OK;
    put32(pair, (uint32_t)hash);
    put32(pair + 4, (uint32_t)(hash >> 32));
    if (err == IKB_OK) err = write_at(s, at, pair, sizeof(pair));
    char path[RDR_SHELF_PATH];
    const size_t len = part_path(s->key, chapter, "loc", path);
    if (err == IKB_OK) return finish(s, path, len);
    (void)finish(s, NULL, 0u);
    return err;
}

/* Of a chapter converted some other time. What cannot be read leads to the
 * beginning of the file. */
static void read_places(rdr_shelf_t *s, uint32_t chapter)
{
    rdr_epub_t *e = s->epub;
    const cart_file_api_t *f = &s->cfg.files;
    char path[RDR_SHELF_PATH];
    void *file = NULL;
    uint64_t size = 0u, hash = 0u;
    bool good = false;
    if (f->open(f->ctx, path, part_path(s->key, chapter, "loc", path), &file, &size) != CART_OK) return;
    uint8_t pair[8];
    for (uint64_t at = 0u; at + sizeof(pair) <= size; at += sizeof(pair)) {
        if (f->read_at(f->ctx, file, at, pair, sizeof(pair)) != CART_OK) break;
        good = get32(pair) == (uint32_t)hash && get32(pair + 4) == (uint32_t)(hash >> 32); /* as the last one is */
        hash = rdr_hash(hash, pair, sizeof(pair));
    }
    for (uint64_t at = 0u; good && at + 2u * sizeof(pair) <= size; at += sizeof(pair)) {
        if (f->read_at(f->ctx, file, at, pair, sizeof(pair)) != CART_OK) break;
        const uint32_t i = get32(pair);
        if (i < e->toc_count) e->place[i] = (rdr_place_t){chapter, get32(pair + 4)};
    }
    f->close(f->ctx, file);
}

/* ---- One chapter ---- */

static void abandon(rdr_shelf_t *s)
{
    rdr_html_close(s->from);
    s->from = NULL;
    s->chapter = RDR_NONE;
    (void)finish(s, NULL, 0u);
}

static bool its_own_fault(ikb_err_t err)
{
    return err == IKB_ERR_FORMAT || err == IKB_ERR_UNSUPPORTED || err == IKB_ERR_LIMIT || err == IKB_ERR_CRC;
}

static ikb_err_t begin(rdr_shelf_t *s, uint32_t chapter)
{
    const ikb_err_t err = rdr_epub_chapter(s->epub, chapter, &s->from, &s->from_reader);
    if (err != IKB_OK) {
        s->from = NULL;
        if (its_own_fault(err)) set_state(s, chapter, RDR_FAILED);
        return err;
    }
    s->chapter = chapter;
    s->at = 0u;
    return IKB_OK;
}

/* A buffer full, and at the end the name. */
static ikb_err_t go_on(rdr_shelf_t *s)
{
    ikb_err_t err = IKB_OK;
    if (!s->out) {
        err = write_places(s, s->chapter);
        if (err == IKB_OK) err = create(s, part_tmp);
        if (err != IKB_OK) return err;
    }
    while (s->fill < BUF_BYTES) {
        const uint32_t n = rdr_html_piece(s->from, s->at, (uint32_t)(BUF_BYTES - s->fill));
        if (n == 0u) {
            char path[RDR_SHELF_PATH];
            const uint32_t chapter = s->chapter;
            const size_t len = part_path(s->key, chapter, "ikc", path);
            err = finish(s, path, len);
            if (err != IKB_OK) return err;
            abandon(s);
            set_state(s, chapter, RDR_READY);
            return IKB_OK;
        }
        err = s->from_reader.io.read_at(s->from_reader.io.ctx, s->at, s->buf + s->fill, n);
        if (err != IKB_OK) return err;
        s->fill += n;
        s->at += n;
    }
    return flush(s);
}

/* This chapter now, whatever else was under way. */
static ikb_err_t convert(rdr_shelf_t *s, uint32_t chapter)
{
    ikb_err_t err = IKB_OK;
    if (s->chapter != chapter) {
        abandon(s);
        err = begin(s, chapter);
    }
    while (err == IKB_OK && s->chapter != RDR_NONE) err = go_on(s);
    if (err != IKB_OK) abandon(s);
    if (err == IKB_ERR_IO) s->stuck = true;
    return err;
}

/* ---- As a source of chapters ---- */

typedef struct {
    rdr_shelf_t *s;
    void        *file;
    uint64_t     size;
} part_t;

static ikb_err_t read_file(const rdr_shelf_t *s, void *file, uint64_t size, uint64_t at, void *dst, size_t n)
{
    if (at > size || n > size - at) return IKB_ERR_FORMAT;
    return from_card(s->cfg.files.read_at(s->cfg.files.ctx, file, at, dst, n));
}

static ikb_err_t part_read(void *ctx, uint64_t at, void *dst, size_t n)
{
    const part_t *p = (const part_t *)ctx;
    return rdr_shelf_yields(p->s) ? IKB_ERR_ABORTED : read_file(p->s, p->file, p->size, at, dst, n);
}

static ikb_err_t part_size(void *ctx, uint64_t *out)
{
    *out = ((const part_t *)ctx)->size;
    return IKB_OK;
}

static ikb_err_t book_read(void *ctx, uint64_t at, void *dst, size_t n)
{
    const rdr_shelf_t *s = (const rdr_shelf_t *)ctx;
    return read_file(s, s->book_file, s->book_size, at, dst, n);
}

static ikb_err_t book_size(void *ctx, uint64_t *out)
{
    *out = ((const rdr_shelf_t *)ctx)->book_size;
    return IKB_OK;
}

static void part_close(part_t *p)
{
    const rdr_shelf_cfg_t *c = &p->s->cfg;
    if (p->file) c->files.close(c->files.ctx, p->file);
    c->alloc.free(c->alloc.ctx, p);
}

static ikb_err_t part_open(rdr_shelf_t *s, uint32_t chapter, part_t **out)
{
    const rdr_shelf_cfg_t *c = &s->cfg;
    part_t *p = (part_t *)c->alloc.alloc(c->alloc.ctx, sizeof(*p));
    if (!p) return IKB_ERR_NOMEM;
    *p = (part_t){.s = s};
    char path[RDR_SHELF_PATH];
    const size_t len = part_path(s->key, chapter, "ikc", path);
    const cart_err_t err = c->files.open(c->files.ctx, path, len, &p->file, &p->size);
    if (err != CART_OK) {
        p->file = NULL;
        part_close(p);
        return err == CART_ERR_NOT_FOUND ? IKB_ERR_FORMAT : from_card(err);
    }
    *out = p;
    return IKB_OK;
}

static ikb_err_t open_part(rdr_shelf_t *s, uint32_t chapter, ikc_reader_t *out)
{
    part_t *p = NULL;
    ikb_err_t err = part_open(s, chapter, &p);
    if (err != IKB_OK) return err;
    const ikb_io_t io = {.read_at = part_read, .get_size = part_size, .ctx = p};
    err = ikc_open(out, &io, NULL);
    if (err == IKB_OK && out->hdr.chapter_uid != chapter) err = IKB_ERR_FORMAT;
    if (err != IKB_OK) part_close(p);
    return err;
}

static ikb_err_t open_chapter(void *ctx, uint32_t index, ikc_reader_t *out)
{
    rdr_shelf_t *s = (rdr_shelf_t *)ctx;
    rdr_epub_t *e = s->epub;
    if (index >= e->chapters) return IKB_ERR_NOT_FOUND;
    s->last = index;
    ikb_err_t err = IKB_OK;
    if (s->merged) {
        err = ikb_open_chapter(&s->book, index, out);
    } else {
        /* A part that is damaged is made once more. */
        for (uint32_t i = 0u; i < 2u; ++i) {
            if (state_of(s, index) == RDR_PENDING && !s->stuck) err = convert(s, index);
            if (err == IKB_ERR_NOMEM || state_of(s, index) != RDR_READY) break;
            err = open_part(s, index, out);
            if (!its_own_fault(err)) break;
            set_state(s, index, RDR_PENDING);
        }
        if (state_of(s, index) == RDR_FAILED) return IKB_ERR_NOT_FOUND;
        if (s->stuck && state_of(s, index) == RDR_PENDING) {
            rdr_chapter_t *c = NULL;
            err = rdr_epub_chapter(e, index, &c, out);
        }
    }
    if (err == IKB_OK) atomic_store_explicit(&e->spine[index].length, out->hdr.text_raw_size + 1u, memory_order_relaxed);
    return err;
}

static void close_chapter(void *ctx, uint32_t index, ikc_reader_t *ch)
{
    (void)ctx;
    (void)index;
    if (ch->io.read_at == part_read) part_close((part_t *)ch->io.ctx);
    else if (ch->io.read_at != book_read) rdr_html_close((rdr_chapter_t *)ch->io.ctx);
}

/* ---- All of them in one file ---- */

static ikb_err_t append(uint8_t *names, size_t *len, uint16_t tag, const char *s)
{
    return s[0] != '\0' ? ikb_meta_append_str(names, NAMES, len, tag, s, strlen(s)) : IKB_OK;
}

/* A book does without if it is too large. */
static uint8_t *read_cover(rdr_shelf_t *s, ikb_cover_input_t *out)
{
    const rdr_epub_t *e = s->epub;
    const ikb_alloc_t *a = &s->cfg.alloc;
    if (e->cover == RDR_NONE || e->zip.entry[e->cover].size > COVER_BYTES) return NULL;
    const uint32_t size = e->zip.entry[e->cover].size;
    uint32_t w = 0u, h = 0u;
    size_t n = 0u;
    rdr_stream_t *in = NULL;
    uint8_t fmt = IKB_PIX_NONE;
    if (rdr_stream_open(&e->zip, e->cover, &in) == IKB_OK) fmt = rdr_picture_size(in, s->buf, BUF_BYTES, &w, &h);
    rdr_stream_close(in);
    if (fmt == IKB_PIX_NONE || w == 0u || h == 0u || w > UINT16_MAX || h > UINT16_MAX) return NULL;
    uint8_t *data = (uint8_t *)a->alloc(a->ctx, size);
    in = NULL;
    if (data && rdr_stream_open(&e->zip, e->cover, &in) == IKB_OK && rdr_stream_read(in, data, size, &n) != IKB_OK) n = 0u;
    rdr_stream_close(in);
    if (n != size) {
        a->free(a->ctx, data);
        return NULL;
    }
    *out = (ikb_cover_input_t){
        .orig_w = (uint16_t)w, .orig_h = (uint16_t)h, .enc_w = (uint16_t)w, .enc_h = (uint16_t)h,
        .pixel_fmt = fmt, .codec = IKB_CODEC_RAW, .data = data, .data_size = size
    };
    return data;
}

static ikb_err_t merge_begin(rdr_shelf_t *s)
{
    rdr_epub_t *e = s->epub;
    const ikb_alloc_t *a = &s->cfg.alloc;
    for (uint32_t i = 0u; i < e->toc_count; ++i) { /* those from another time */
        for (uint32_t k = e->toc[i].chapter; e->place[i].chapter == RDR_NONE; ++k) {
            if (state_of(s, k) == RDR_READY) read_places(s, k);
            if (e->place[i].chapter == RDR_NONE && e->spine[k].part + 1u == e->spine[k].parts) {
                e->place[i] = (rdr_place_t){e->toc[i].chapter, 0u};
            }
        }
    }
    s->yields = false; /* what follows is short */
    ikb_err_t err = create(s, book_tmp);
    if (err != IKB_OK) return err;
    ikb_toc_input_t *toc = (ikb_toc_input_t *)a->alloc(a->ctx, (e->toc_count + 1u) * sizeof(*toc));
    uint8_t *names = (uint8_t *)a->alloc(a->ctx, NAMES);
    if (!toc || !names) err = IKB_ERR_NOMEM;
    for (uint32_t i = 0u; i < e->toc_count && err == IKB_OK; ++i) {
        const rdr_place_t at = e->place[i];
        toc[i] = (ikb_toc_input_t){
            .chapter_index = at.chapter, .text_offset = state_of(s, at.chapter) == RDR_READY ? at.offset : 0u,
            .title = e->titles + e->toc[i].title, .title_len = e->toc[i].title_len, .level = e->toc[i].level
        };
    }
    size_t len = 0u;
    if (err == IKB_OK) err = append(names, &len, IKB_META_TITLE, e->title);
    if (err == IKB_OK) err = append(names, &len, IKB_META_AUTHOR, e->author);
    if (err == IKB_OK) err = append(names, &len, IKB_META_LANG, e->lang);
    if (err == IKB_OK) err = append(names, &len, IKB_META_GENERATOR, "CartOS EPUB");
    ikb_cover_input_t cover;
    uint8_t *data = err == IKB_OK ? read_cover(s, &cover) : NULL;
    const ikb_io_t dst = {.write_at = write_at, .ctx = s};
    const ikb_book_meta_buf_t meta = {.data = names, .size = (uint32_t)len};
    if (err == IKB_OK) err = ikb_merge_begin(&s->merger, &dst, &meta, data ? &cover : NULL, toc, e->toc_count, e->chapters, a);
    a->free(a->ctx, data);
    a->free(a->ctx, names);
    a->free(a->ctx, toc);
    return err;
}

static void merge_abandon(rdr_shelf_t *s)
{
    if (s->merger.active) ikb_merge_abort(&s->merger);
    (void)finish(s, NULL, 0u);
}

bool rdr_shelf_doubt(rdr_shelf_t *s, uint32_t chapter)
{
    if (s->merged || s->stuck || state_of(s, chapter) != RDR_READY || ++s->remade > REMAKE) return false;
    merge_abandon(s);
    remove_part(&s->cfg, s->key, chapter);
    set_state(s, chapter, RDR_PENDING);
    return true;
}

static ikb_err_t merge_one(rdr_shelf_t *s)
{
    const uint32_t i = s->merger.added_chapters;
    if (state_of(s, i) == RDR_FAILED) return ikb_merge_add_missing(&s->merger, i, 0u);
    part_t *p = NULL;
    ikb_err_t err = part_open(s, i, &p);
    if (err == IKB_OK) {
        const ikb_io_t io = {.read_at = part_read, .get_size = part_size, .ctx = p};
        err = ikb_merge_add_ikc(&s->merger, &io, false);
        part_close(p);
    }
    return its_own_fault(err) && !rdr_shelf_doubt(s, i) ? IKB_ERR_IO : err; /* not what was written */
}

static void close_book(rdr_shelf_t *s)
{
    if (s->book_file) s->cfg.files.close(s->cfg.files.ctx, s->book_file);
    s->book_file = NULL;
}

static ikb_err_t merge_end(rdr_shelf_t *s)
{
    char path[RDR_SHELF_PATH];
    const size_t len = rdr_shelf_book(s->key, path);
    ikb_err_t err = ikb_merge_finish(&s->merger);
    if (err == IKB_OK) err = finish(s, path, len);
    if (err != IKB_OK) return err;
    const cart_file_api_t *f = &s->cfg.files;
    if (f->open(f->ctx, path, len, &s->book_file, &s->book_size) != CART_OK) {
        s->book_file = NULL;
        return IKB_ERR_IO;
    }
    const ikb_io_t io = {.read_at = book_read, .get_size = book_size, .ctx = s};
    err = ikb_open(&s->book, &io, NULL);
    if (err == IKB_OK && s->book.hdr.chapter_count != s->epub->chapters) err = IKB_ERR_FORMAT;
    if (err != IKB_OK) {
        close_book(s);
        rdr_shelf_discard(&s->cfg, s->key);
        return IKB_ERR_IO; /* the card does not keep what it is given */
    }
    s->merged = true;
    return IKB_OK;
}

/* ---- Steps ---- */

static rdr_step_t stop_working(rdr_shelf_t *s)
{
    abandon(s);
    merge_abandon(s);
    s->cfg.alloc.free(s->cfg.alloc.ctx, s->buf);
    s->buf = NULL;
    atomic_store(&s->parts, PARTS);
    return RDR_STEP_DONE;
}

/* The next one to read, or else the first. */
static uint32_t next_chapter(const rdr_shelf_t *s)
{
    const uint32_t n = s->epub->chapters;
    for (uint32_t i = 0u; i < n; ++i) {
        const uint32_t k = (s->last + i) % n;
        if (state_of(s, k) == RDR_PENDING) return k;
    }
    return RDR_NONE;
}

static rdr_step_t sweep(rdr_shelf_t *s)
{
    for (uint32_t i = 0u; i < SWEEP && s->swept < s->epub->chapters; ++i) remove_part(&s->cfg, s->key, s->swept++);
    if (s->swept < s->epub->chapters) return RDR_STEP_MORE;
    remove_dir(&s->cfg, s->key);
    return stop_working(s);
}

static rdr_step_t merge(rdr_shelf_t *s, ikb_err_t *err)
{
    if (!s->merger.active) {
        *err = merge_begin(s);
    } else if (s->merger.added_chapters < s->epub->chapters) {
        *err = merge_one(s);
        if (*err == IKB_OK) show_progress(s, s->merger.added_chapters);
        if (its_own_fault(*err)) *err = IKB_OK; /* begins again */
    } else {
        *err = merge_end(s);
        if (*err == IKB_OK) return RDR_STEP_MERGED;
    }
    return *err == IKB_OK ? RDR_STEP_NEWS : RDR_STEP_MORE;
}

static rdr_step_t no_room(rdr_shelf_t *s, uint32_t chapter, bool last)
{
    if (s->chapter != RDR_NONE) abandon(s);
    else merge_abandon(s);
    if (!last) return RDR_STEP_ROOM;
    if (chapter == RDR_NONE) {
        s->stuck = true;
        return RDR_STEP_MORE;
    }
    s->poor = true;
    set_state(s, chapter, RDR_FAILED);
    return RDR_STEP_NEWS;
}

rdr_step_t rdr_shelf_step(rdr_shelf_t *s, bool last)
{
    if (s->merged) return sweep(s);
    if (s->stuck) return stop_working(s);
    ikb_err_t err = IKB_OK;
    rdr_step_t step = RDR_STEP_MORE;
    uint32_t chapter = s->chapter;
    if (chapter != RDR_NONE) {
        err = go_on(s);
        if (err == IKB_OK && s->chapter == RDR_NONE) step = RDR_STEP_NEWS;
    } else if ((chapter = next_chapter(s)) != RDR_NONE) {
        merge_abandon(s); /* in case it is to be made once more */
        s->yields = true;
        err = begin(s, chapter);
    } else if (s->poor) {
        return stop_working(s); /* the next opening tries again */
    } else {
        s->yields = true;
        step = merge(s, &err);
    }
    s->yields = false;
    if (err == IKB_OK) return step;
    if (chapter != RDR_NONE && state_of(s, chapter) == RDR_FAILED) return RDR_STEP_NEWS;
    if (err == IKB_ERR_NOMEM) return no_room(s, chapter, last);
    if (err == IKB_ERR_ABORTED) {
        if (!s->merger.active) abandon(s);
        return RDR_STEP_LATER;
    }
    s->stuck = true;
    return RDR_STEP_MORE;
}

ikb_err_t rdr_shelf_place(rdr_shelf_t *s, uint32_t toc, rdr_place_t *out)
{
    rdr_epub_t *e = s->epub;
    for (uint32_t k = e->toc[toc].chapter; e->place[toc].chapter == RDR_NONE; ++k) {
        if (state_of(s, k) == RDR_READY) {
            read_places(s, k);
        } else if (state_of(s, k) == RDR_PENDING) {
            ikc_reader_t ch;
            const ikb_err_t err = open_chapter(s, k, &ch);
            if (err == IKB_OK) close_chapter(s, k, &ch);
            else if (err != IKB_ERR_NOT_FOUND) return err;
        }
        if (e->place[toc].chapter == RDR_NONE && e->spine[k].part + 1u == e->spine[k].parts) {
            e->place[toc] = (rdr_place_t){e->toc[toc].chapter, 0u};
        }
    }
    *out = e->place[toc];
    return IKB_OK;
}

/* ---- */

static bool seen(void *to, const char *name, bool is_dir)
{
    rdr_shelf_t *s = (rdr_shelf_t *)to;
    uint32_t chapter = 0u;
    if (is_dir || strlen(name) != 9u || strcmp(name + 5, ".ikc") != 0) return true;
    for (uint32_t i = 0u; i < 5u; ++i) {
        if (name[i] < '0' || name[i] > '9') return true;
        chapter = chapter * 10u + (uint32_t)(name[i] - '0');
    }
    if (chapter < s->epub->chapters) set_state(s, chapter, RDR_READY);
    return true;
}

static uint32_t chapter_count(void *ctx) { return ((const rdr_shelf_t *)ctx)->epub->chapters; }

static ikb_err_t chapter_meta(void *ctx, uint32_t index, rd_chapter_meta_t *out)
{
    const rdr_epub_t *e = ((const rdr_shelf_t *)ctx)->epub;
    if (index >= e->chapters) return IKB_ERR_NOT_FOUND;
    *out = (rd_chapter_meta_t){.chapter_uid = index, .text_raw_size = e->spine[index].bytes};
    return IKB_OK;
}

ikb_err_t rdr_shelf_open(rdr_shelf_t *s, const rdr_shelf_cfg_t *cfg, const char *key, rdr_epub_t *epub,
                         rd_source_t *out)
{
    *s = (rdr_shelf_t){.cfg = *cfg, .epub = epub, .chapter = RDR_NONE};
    memcpy(s->key, key, sizeof(s->key));
    s->state = (atomic_uchar *)cfg->alloc.alloc(cfg->alloc.ctx, epub->chapters * sizeof(*s->state));
    if (!s->state) return IKB_ERR_NOMEM;
    for (uint32_t i = 0u; i < epub->chapters; ++i) atomic_init(&s->state[i], RDR_PENDING);
    char path[RDR_SHELF_PATH];
    (void)cfg->dirs.scan(cfg->dirs.ctx, path, join(path, key, ""), seen, s); /* usually not there */
    *out = (rd_source_t){
        .chapter_count = chapter_count, .chapter_meta = chapter_meta, .open_chapter = open_chapter,
        .close_chapter = close_chapter, .ctx = s
    };
    return IKB_OK;
}

void rdr_shelf_close(rdr_shelf_t *s)
{
    if (!s->epub) return;
    (void)stop_working(s);
    close_book(s);
    s->cfg.alloc.free(s->cfg.alloc.ctx, s->state);
    *s = (rdr_shelf_t){0};
}
