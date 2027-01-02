/* EPUBs on the card: converted chapter by chapter, kept, gone on with after any
 * interruption, put together at the end, and the same pages all along.
 * With paths as arguments: converts those books and says how long it took. */
#include "nap.h"
#include "cart_posix.h"
#include "cart_reader_v1.h"
#include "driver.h"
#include "epub_gen.h"
#include "mod_ibreader.h"
#include "rdr_priv.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define W 480u
#define H 640u
#define CHAPTERS 6u
#define STEPS    400u /* more than the whole book takes */

static hl_env_t           env;
static pthread_mutex_t    mu = PTHREAD_MUTEX_INITIALIZER;
static uint32_t           heap_fail; /* this allocation from now fails, 0 = none */
static cart_posix_files_t files;
static mod_ibreader_t    *mod;
static cart_service_t     svc;
static char               root[64];

static void *heap_alloc(void *ctx, size_t n)
{
    (void)ctx;
    if (heap_fail != 0u && --heap_fail == 0u) return NULL;
    return hl_alloc(&env, n);
}
static void heap_free(void *ctx, void *p) { (void)ctx; hl_free(&env, p); }
static uint64_t clock_us;
static uint64_t heap_now(void *ctx) { (void)ctx; return clock_us; }
static void heap_lock(void *ctx) { (void)ctx; assert(pthread_mutex_lock(&mu) == 0); }
static void heap_unlock(void *ctx) { (void)ctx; assert(pthread_mutex_unlock(&mu) == 0); }

/* ---- A card that fails on demand ---- */

static struct {
    cart_store_api_t to;
    uint32_t         fail_at; /* this call from now fails, 0 = none */
    bool             for_good;
    cart_err_t       err;
    uint32_t         chapters, books, places; /* finished under their names */
} card;

static bool broke(void)
{
    if (card.fail_at == 0u || --card.fail_at != 0u) return false;
    if (card.for_good) card.fail_at = 1u;
    return true;
}
static cart_err_t c_create(void *ctx, const char *path, size_t len, void **out)
{
    (void)ctx;
    return broke() ? card.err : card.to.create(card.to.ctx, path, len, out);
}
static cart_err_t c_write(void *ctx, void *file, uint64_t at, const void *src, size_t n)
{
    (void)ctx;
    return broke() ? card.err : card.to.write_at(card.to.ctx, file, at, src, n);
}
static cart_err_t c_finish(void *ctx, void *file, const char *name, size_t len)
{
    (void)ctx;
    if (name && broke()) {
        (void)card.to.finish(card.to.ctx, file, NULL, 0u);
        return card.err;
    }
    const cart_err_t err = card.to.finish(card.to.ctx, file, name, len);
    if (name && err == CART_OK && memcmp(name + len - 4u, ".ikc", 4u) == 0) ++card.chapters;
    if (name && err == CART_OK && memcmp(name + len - 4u, ".ikb", 4u) == 0) ++card.books;
    if (name && err == CART_OK && memcmp(name + len - 4u, ".ikp", 4u) == 0) ++card.places;
    return err;
}
static cart_err_t c_remove(void *ctx, const char *path, size_t len)
{
    (void)ctx;
    return card.to.remove(card.to.ctx, path, len);
}

/* ---- Files ---- */

static void each_file(const char *below, void (*fn)(const char *path, bool dir, void *ctx), void *ctx)
{
    char path[512];
    (void)snprintf(path, sizeof(path), "%s%s", root, below);
    DIR *d = opendir(path);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char sub[300], full[512];
        struct stat st;
        (void)snprintf(sub, sizeof(sub), "%.150s/%.140s", below, e->d_name);
        (void)snprintf(full, sizeof(full), "%s%s", root, sub);
        assert(lstat(full, &st) == 0);
        if (S_ISDIR(st.st_mode)) each_file(sub, fn, ctx);
        fn(full, S_ISDIR(st.st_mode), ctx);
    }
    (void)closedir(d);
}

static void unlink_it(const char *path, bool dir, void *ctx)
{
    (void)ctx;
    assert((dir ? rmdir(path) : unlink(path)) == 0);
}
static void clear_shelf(void)
{
    each_file("/.cartos", unlink_it, NULL);
    each_file("/cartos", unlink_it, NULL);
}

typedef struct {
    uint32_t ikc, loc, ikb, tmp, dirs;
    char     first[512]; /* an .ikc, else the .ikb */
} count_t;

static void count_it(const char *path, bool dir, void *ctx)
{
    count_t *c = (count_t *)ctx;
    const char *end = path + strlen(path) - 4u;
    if (dir) ++c->dirs;
    else if (strcmp(end, ".ikc") == 0) ++c->ikc;
    else if (strcmp(end, ".loc") == 0) ++c->loc;
    else if (strcmp(end, ".ikb") == 0) ++c->ikb;
    else if (strcmp(end, ".tmp") == 0) ++c->tmp;
    else assert(false);
    if (!dir && (strcmp(end, ".ikc") == 0 || (strcmp(end, ".ikb") == 0 && c->ikc == 0u))) strcpy(c->first, path);
}
static count_t shelf(void)
{
    static count_t c;
    c = (count_t){0};
    each_file("/.cartos", count_it, &c);
    return c;
}

static void put(const char *name, const void *data, size_t n)
{
    char path[512];
    (void)snprintf(path, sizeof(path), "%s/%s", root, name);
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(data, 1u, n, f) == n && fclose(f) == 0);
}

static void make_book(const char *name, gen_epub_t g)
{
    static uint8_t data[GEN_EPUB_MAX];
    put(name, data, gen_epub(&g, data));
}

/* ---- Host ---- */

static uint64_t unix_s(void) { return 1ull << 32 | 1800000000u; }

static void boot_as(uint32_t doc_bytes, bool keep, cart_notify_t notify)
{
    hl_init(&env, &drv_registry, "home", "home");
    env.cfg.memory.max_app_host_bytes = 8u * MIB;
    env.cfg.memory.app_pool_bytes = 16u * MIB;
    hl_create(&env);
    const cart_sys_hal_t sys = {
        .alloc_fn = heap_alloc, .free_fn = heap_free, .now_us = heap_now, .lock_fn = heap_lock, .unlock_fn = heap_unlock
    };
    assert(cart_posix_files_init(&files, root) == CART_OK);
    card.to = cart_posix_store_interface(&files);
    card.chapters = card.books = card.places = 0u;
    mod_ibreader_cfg_t cfg = {
        .sys = &sys, .files = cart_posix_files_interface(&files), .notify = notify, .doc_bytes = doc_bytes,
        .unix_s = unix_s, .device_id = {0xA1u}
    };
    if (keep) {
        cfg.dirs = cart_posix_dirs_interface(&files);
        cfg.store = (cart_store_api_t){.create = c_create, .write_at = c_write, .finish = c_finish, .remove = c_remove};
    }
    assert(mod_ibreader_create(&cfg, &mod) == CART_OK);
    svc = mod_ibreader_service(mod);
    hl_register(&env, &svc, NULL);
    drv_begin(&env, CART_READER_SERVICE);
    hl_start(&env, "home");
}
static void boot(bool keep) { boot_as(1u * MIB, keep, (cart_notify_t){0}); }

static void finish(void)
{
    cart_host_shutdown(env.host);
    assert(mod_ibreader_destroy(mod) == CART_OK);
    cart_posix_files_deinit(&files);
    hl_finish(&env);
}

static bool threaded; /* the work is done elsewhere, and only there */

static void wait_for(uint32_t slot)
{
    while (threaded && !drv_result(slot)->done) nap_us(50);
    for (uint32_t i = 0u; !drv_result(slot)->done; ++i) {
        assert(i < 20u);
        (void)mod_ibreader_work(mod);
        (void)drv_result(slot);
    }
}

static void all_work(void)
{
    uint32_t n = 0u;
    while (mod_ibreader_work(mod) == CART_WORK_NOW) assert(++n < STEPS);
}

static cart_err_t start_open(const char *uri)
{
    uint8_t req[300];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    const cart_reader_source_t src = {
        .kind = CART_READER_SOURCE_URI, .uri = (const uint8_t *)uri, .uri_len = (uint16_t)strlen(uri)
    };
    cart_reader_source_encode(&w, &src);
    assert(!w.bad);
    return drv_start(0u, CART_READER_OP_OPEN, req, w.len);
}

static cart_err_t try_open(const char *uri, cart_handle_t *doc)
{
    const cart_err_t err = start_open(uri);
    if (err != CART_OK) return err;
    wait_for(0u);
    *doc = drv_result(0u)->handle;
    return drv_result(0u)->err;
}

static cart_handle_t open_book(const char *uri)
{
    cart_handle_t doc = CART_HANDLE_INVALID;
    assert(try_open(uri, &doc) == CART_OK && doc != CART_HANDLE_INVALID);
    return doc;
}

typedef struct {
    cart_err_t         err;
    cart_reader_page_t at;
    uint64_t           look; /* hash of the pixels */
    uint32_t           dark;
} shown_t;

static uint16_t tall = H; /* of a page */

static shown_t render(cart_handle_t doc, cart_reader_loc_t at)
{
    uint8_t req[CART_READER_RENDER_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    const cart_reader_render_t q = {.doc = doc, .at = at, .width = W, .height = tall, .format = CART_PIX_I4};
    cart_reader_render_encode(&w, &q);
    shown_t s = {.err = drv_start(1u, CART_READER_OP_RENDER, req, w.len)};
    if (s.err != CART_OK) return s;
    wait_for(1u);
    const drv_result_t *r = drv_result(1u);
    s.err = r->err;
    if (s.err != CART_OK) return s;
    const cart_surface_desc_t *p = (const cart_surface_desc_t *)cart_handle_get(env.host, r->handle, CART_TYPE_SURFACE);
    assert(p && cart_reader_page_decode(r->payload, r->len, &s.at));
    s.look = rdr_hash(0u, p->pixels, p->pixel_bytes);
    for (size_t i = 0u; i < p->pixel_bytes; ++i) s.dark += p->pixels[i] != 0xFFu;
    drv_drop(r->handle);
    return s;
}
static shown_t page(cart_handle_t doc, uint32_t chapter, uint32_t offset)
{
    return render(doc, (cart_reader_loc_t){chapter, offset});
}

static cart_reader_state_t state(cart_handle_t doc, uint32_t chapter)
{
    uint8_t req[8], resp[CART_READER_STATE_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_pair_encode(&w, doc, chapter);
    size_t len = sizeof(resp);
    cart_reader_state_t s;
    assert(drv_call(CART_READER_OP_GET_STATE, req, w.len, resp, &len) == CART_OK);
    assert(cart_reader_state_decode(resp, len, &s));
    return s;
}

static uint32_t contents(cart_handle_t doc, cart_reader_toc_t out[8])
{
    uint8_t req[CART_READER_TOC_REQ_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_toc_req_encode(&w, &(cart_reader_toc_req_t){.doc = doc, .limit = 8u});
    assert(drv_start(2u, CART_READER_OP_GET_TOC, req, w.len) == CART_OK);
    wait_for(2u);
    const drv_result_t *r = drv_result(2u);
    cart_reader_toc_head_t head;
    assert(r->err == CART_OK && cart_reader_toc_head_decode(r->payload, r->len, &head) && head.end);
    const cart_blob_desc_t *b = (const cart_blob_desc_t *)cart_handle_get(env.host, r->handle, CART_TYPE_BLOB);
    cart_rd_t rd = cart_rd_init(b->data, b->len);
    for (uint32_t i = 0u; i < head.count; ++i) assert(cart_reader_toc_decode(&rd, &out[i]));
    drv_drop(r->handle);
    return head.count;
}

/* ---- Tests ---- */

typedef struct {
    shown_t  page[64];
    uint32_t pages;
    shown_t  place[8]; /* of the contents */
    uint32_t places;
} whole_t;

/* All pages but those in the middle of the long file, and where the contents lead. */
static void look(cart_handle_t doc, whole_t *out)
{
    *out = (whole_t){0};
    cart_reader_loc_t at = {0u, 0u};
    for (uint32_t same = 0u, last = UINT32_MAX;;) {
        const shown_t s = render(doc, at);
        assert(s.err == CART_OK && out->pages < 64u && s.dark > 20u);
        assert(s.at.start.chapter == at.chapter && s.at.start.offset == at.offset);
        out->page[out->pages++] = s;
        if ((s.at.flags & CART_READER_PAGE_LAST) != 0u) break;
        at = s.at.next;
        same = at.chapter == last ? same + 1u : 0u;
        last = at.chapter;
        if (same == 3u && at.chapter + 1u < CHAPTERS) at = (cart_reader_loc_t){at.chapter + 1u, 0u};
    }
    cart_reader_toc_t toc[8];
    out->places = contents(doc, toc);
    for (uint32_t i = 0u; i < out->places; ++i) {
        out->place[i] = render(doc, toc[i].at);
        assert(out->place[i].err == CART_OK);
    }
}

static void same(const whole_t *a, const whole_t *b)
{
    assert(a->pages == b->pages && a->places == b->places);
    for (uint32_t i = 0u; i < a->pages; ++i) {
        assert(a->page[i].look == b->page[i].look && a->page[i].at.start.offset == b->page[i].at.start.offset);
    }
    for (uint32_t i = 0u; i < a->places; ++i) {
        assert(a->place[i].look == b->place[i].look && a->place[i].at.start.chapter == b->place[i].at.start.chapter &&
               a->place[i].at.start.offset == b->place[i].at.start.offset);
    }
}

static whole_t reference, now;

static void test_without_a_card(void)
{
    boot(false);
    const cart_handle_t doc = open_book("book.epub");
    assert(state(doc, 0u).parts == CART_READER_PARTS && state(doc, 0u).ready == CHAPTERS);
    look(doc, &reference);
    assert(reference.pages > 8u && reference.places == 5u);
    assert(reference.place[2].at.start.chapter == 1u);
    assert(reference.place[4].at.start.chapter == 4u && reference.place[4].at.start.offset > 0u);
    finish();
    assert(shelf().dirs == 0u);
    /* The other ways to say the same. */
    static const gen_epub_t ways[] = {{.stored = true, .short_file = true}, {.ncx = true}};
    for (uint32_t i = 0u; i < 2u; ++i) {
        if (i == 0u) continue; /* without the long file it is another book */
        make_book("way.epub", ways[i]);
        boot(false);
        look(open_book("way.epub"), &now);
        same(&reference, &now);
        finish();
    }
    static const gen_epub_t shut[] = {{.locked = true}, {.drm = true}};
    for (uint32_t i = 0u; i < 2u; ++i) {
        make_book("way.epub", shut[i]);
        boot(false);
        cart_handle_t doc2 = CART_HANDLE_INVALID;
        assert(try_open("way.epub", &doc2) == CART_ERR_VERSION);
        finish();
    }
}

/* From the first opening to the finished file, looked at on every stage. */
static void test_from_start_to_end(void)
{
    clear_shelf();
    boot(true);
    cart_handle_t doc = open_book("book.epub");
    cart_reader_state_t s = state(doc, 0u);
    assert(s.chapters == CHAPTERS && s.ready == 0u && s.parts == 0u && s.chapter == CART_READER_CHAPTER_PENDING);
    uint32_t before = 0u, n = 0u;
    bool started = false;
    while (mod_ibreader_work(mod) == CART_WORK_NOW) {
        s = state(doc, 0u);
        assert(s.parts >= before && ++n < STEPS);
        before = s.parts;
        if (!started && s.ready != 0u) assert(s.ready == 1u && s.chapter == CART_READER_CHAPTER_READY);
        started = s.ready != 0u;
    }
    assert(s.ready == CHAPTERS && s.failed == 0u && state(doc, 0u).parts == CART_READER_PARTS);
    assert(card.chapters == CHAPTERS && card.books == 1u && drv_events(CART_EV_SERVICE) >= 1u);
    assert(cart_reader_news_decode(drv_last(CART_EV_SERVICE), drv_last(CART_EV_SERVICE)->source_svc_id));
    count_t c = shelf();
    assert(c.ikb == 1u && c.ikc == 0u && c.loc == 0u && c.tmp == 0u && c.dirs == 1u);
    look(doc, &now); /* the document that was open all the time */
    same(&reference, &now);
    drv_drop(doc);
    /* Another name does not matter. */
    char a[512], b[512];
    (void)snprintf(a, sizeof(a), "%s/book.epub", root);
    (void)snprintf(b, sizeof(b), "%s/other.epub", root);
    assert(rename(a, b) == 0);
    doc = open_book("other.epub");
    assert(state(doc, 0u).parts == CART_READER_PARTS && mod_ibreader_work(mod) == CART_WORK_IDLE);
    look(doc, &now);
    same(&reference, &now);
    cart_reader_toc_t toc[8];
    assert(contents(doc, toc) == 5u && strcmp(toc[2].title, "Second half") == 0 && toc[2].level == 1u);
    assert(card.chapters == CHAPTERS);
    drv_drop(doc);
    assert(rename(b, a) == 0);
    finish();
    /* What is in the finished file says what it is. */
    FILE *f = fopen(c.first, "rb");
    static char data[4096];
    assert(f && fread(data, 1u, sizeof(data), f) == sizeof(data) && fclose(f) == 0);
    bool title = false;
    for (size_t i = 0u; i + 5u < sizeof(data); ++i) title = title || memcmp(data + i, "A & B", 5u) == 0;
    assert(title);
}

/* The card is taken out, or the power goes, after any number of steps. */
static void test_goes_on(void)
{
    for (uint32_t steps = 0u, whole = 0u; whole == 0u; steps += 2u) {
        clear_shelf();
        uint32_t made = 0u, rounds = 0u;
        bool done = false;
        for (; !done && rounds < 20u; ++rounds) { /* a few steps never get through a chapter, or the end */
            boot(true);
            const cart_handle_t doc = open_book("book.epub");
            const cart_reader_state_t s = state(doc, 0u);
            assert(s.parts == CART_READER_PARTS || s.ready == made); /* nothing is lost */
            if (rounds == 1u) assert(page(doc, 1u, 0u).look == reference.page[1].look);
            for (uint32_t i = 0u; i < steps + 1u && !done; ++i) done = mod_ibreader_work(mod) != CART_WORK_NOW;
            made += card.chapters;
            if (rounds == 0u && done) whole = 1u;
            /* As it would be left behind: a file in the making and one not swept away. */
            finish();
            if (shelf().ikc != 0u) {
                char junk[520];
                (void)snprintf(junk, sizeof(junk), "%s", shelf().first);
                strcpy(strrchr(junk, '/'), "/part.tmp");
                FILE *f = fopen(junk, "wb");
                assert(f && fputs("half", f) >= 0 && fclose(f) == 0);
            }
        }
        assert(made <= CHAPTERS && (steps < 20u || done));
        if (!done) continue;
        boot(true);
        look(open_book("book.epub"), &now);
        same(&reference, &now);
        assert(card.chapters == 0u);
        finish();
        const count_t c = shelf();
        assert(c.ikb == 1u && c.ikc == 0u && c.tmp == 0u && c.dirs == 1u);
    }
}

/* Whoever goes somewhere does not wait for what comes before. */
static void test_asked_for_first(void)
{
    clear_shelf();
    boot(true);
    const cart_handle_t doc = open_book("book.epub");
    cart_reader_toc_t toc[8];
    assert(contents(doc, toc) == 5u && toc[4].state == CART_READER_CHAPTER_PENDING);
    for (uint32_t i = 0u; i < 3u; ++i) (void)mod_ibreader_work(mod); /* something is under way */
    const shown_t s = render(doc, toc[4].at);
    assert(s.look == reference.place[4].look && state(doc, 4u).chapter == CART_READER_CHAPTER_READY);
    assert(state(doc, 5u).chapter == CART_READER_CHAPTER_PENDING);
    const uint32_t ready = state(doc, 0u).ready;
    while (state(doc, 0u).ready == ready) assert(mod_ibreader_work(mod) == CART_WORK_NOW);
    assert(state(doc, 5u).chapter == CART_READER_CHAPTER_READY); /* the one after */
    /* Held back by the host: nothing goes on but pages. */
    mod_ibreader_hold(mod, true);
    assert(mod_ibreader_work(mod) == CART_WORK_IDLE && !mod_ibreader_busy(mod));
    assert(page(doc, 1u, 0u).look == reference.page[1].look);
    mod_ibreader_hold(mod, false);
    all_work();
    look(doc, &now);
    same(&reference, &now);
    assert(card.chapters == CHAPTERS);
    finish();
}

static cart_reader_loc_t left_at(cart_handle_t doc)
{
    uint8_t req[4], resp[8];
    size_t len = sizeof(resp);
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, doc);
    assert(drv_call(CART_READER_OP_GET_PLACE, req, w.len, resp, &len) == CART_OK && len == sizeof(resp));
    cart_rd_t r = cart_rd_init(resp, len);
    return cart_reader_loc_decode(&r);
}
static bool is_at(cart_handle_t doc, uint32_t chapter, uint32_t offset)
{
    const cart_reader_loc_t left = left_at(doc), at = page(doc, left.chapter, left.offset).at.start;
    return at.chapter == chapter && at.offset == offset;
}

/* The one file about a place there is, as it is on the card. */
typedef struct {
    char     path[512];
    uint8_t  data[512];
    size_t   n;
    uint32_t count;
} progress_t;

static void progress_it(const char *path, bool dir, void *ctx)
{
    progress_t *p = (progress_t *)ctx;
    if (dir) return;
    assert(strstr(path, "/cartos/user/") && strcmp(path + strlen(path) - 4u, ".ikp") == 0);
    strcpy(p->path, path);
    FILE *f = fopen(path, "rb");
    assert(f);
    p->n = fread(p->data, 1u, sizeof(p->data), f);
    assert(feof(f) && fclose(f) == 0);
    ++p->count;
}
static progress_t *progress(void)
{
    static progress_t p;
    p = (progress_t){0};
    each_file("/cartos", progress_it, &p);
    assert(p.count == 1u && p.n > 92u);
    return &p;
}
static uint32_t le(const uint8_t *p, uint32_t n)
{
    uint32_t v = 0u;
    while (n-- != 0u) v = v << 8 | p[n];
    return v;
}
static void set32(uint8_t *p, uint32_t v)
{
    for (uint32_t i = 0u; i < 4u; ++i) p[i] = (uint8_t)(v >> 8u * i);
}
static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    uint32_t c = UINT32_MAX;
    for (; n != 0u; --n) {
        c ^= *p++;
        for (uint32_t i = 0u; i < 8u; ++i) c = c >> 1 ^ (c & 1u ? 0xEDB88320u : 0u);
    }
    return ~c;
}
static void rewrite(progress_t *p, bool right)
{
    set32(p->data + 0x10, (uint32_t)p->n - 32u);
    set32(p->data + 0x14, crc32_of(p->data + 32u, p->n - 32u) + (right ? 0u : 1u));
    FILE *f = fopen(p->path, "wb");
    assert(f && fwrite(p->data, 1u, p->n, f) == p->n && fclose(f) == 0);
}
/* Where the numbers of the position are. */
enum { AT_UID = 44, AT_CHAPTER = 52, AT_OFFSET = 60, AT_SIZE = 68, AT_CRC = 76, AT_PARTS = 84, AT_QUOTE = 92 };

static void copy_it(const char *path, bool dir, void *ctx)
{
    (void)ctx;
    static uint8_t data[GEN_EPUB_MAX];
    if (dir) return;
    FILE *f = fopen(path, "rb");
    assert(f);
    const size_t n = fread(data, 1u, sizeof(data), f);
    assert(feof(f) && fclose(f) == 0);
    put("plain.ikb", data, n);
}

/* The bytes of the file, as the format has them. */
static void check_progress(cart_reader_page_t at, uint32_t sequence, bool finished)
{
    const progress_t *p = progress();
    const uint8_t *d = p->data;
    assert(memcmp(d, "IKU1", 4u) == 0 && le(d + 4, 2u) == 1u && le(d + 6, 2u) == 1u && le(d + 8, 4u) == 0u);
    assert(le(d + 0xC, 4u) == 1u && le(d + 0x10, 4u) == p->n - 32u && le(d + 0x14, 4u) == crc32_of(d + 32, p->n - 32u));
    char name[40];
    (void)snprintf(name, sizeof(name), "/%08x%08x.ikp", le(d + 0x1C, 4u), le(d + 0x18, 4u));
    assert(strcmp(p->path + strlen(p->path) - strlen(name), name) == 0);
    assert(le(d + 32, 4u) == p->n - 36u && le(d + 36, 2u) == 1u);
    for (uint32_t i = 0u; i < 6u; ++i) assert(le(d + 40 + 8u * i, 2u) == i + 1u && le(d + 42 + 8u * i, 2u) == 4u);
    assert(le(d + AT_CHAPTER, 4u) == at.start.chapter && le(d + AT_OFFSET, 4u) == at.start.offset);
    assert(le(d + AT_PARTS, 4u) <= CART_READER_PARTS && le(d + 88, 2u) == 7u);
    const uint32_t quote = le(d + 90, 2u);
    assert(quote > 80u && quote <= 96u && le(d + 38, 2u) == 52u + quote);
    const uint8_t *more = d + AT_QUOTE + quote;
    assert(le(more, 2u) == 2u && le(more + 2, 2u) == 1u && more[4] == (finished ? 1u : 0u));
    assert(le(more + 5, 2u) == 3u && le(more + 7, 2u) == 8u && le(more + 9, 4u) == 1800000000u && le(more + 13, 4u) == 1u);
    assert(le(more + 17, 2u) == 4u && le(more + 19, 2u) == 4u && le(more + 21, 4u) == sequence);
    assert(le(more + 25, 2u) == 5u && le(more + 27, 2u) == 16u && more[29] == 0xA1u && more + 45 == d + p->n);
}

/* A book opens where it was left, whatever became of the device or the file's name. */
static void test_place(void)
{
    clear_shelf();
    make_book("short.epub", (gen_epub_t){.short_file = true});
    boot(true);
    cart_handle_t doc = open_book("book.epub");
    assert(is_at(doc, 0u, 0u));
    mod_ibreader_hold(mod, true); /* no conversion */
    /* Another chapter is written down at once. */
    const cart_reader_loc_t there = page(doc, 3u, UINT32_MAX).at.start;
    assert(there.chapter == 3u && there.offset != 0u && card.places == 0u);
    assert(mod_ibreader_work(mod) == CART_WORK_IDLE && card.places == 1u);
    /* Leafing on is not, staying is. */
    (void)page(doc, 3u, 0u);
    assert(mod_ibreader_work(mod) == 5000000u);
    clock_us += 4000000u;
    (void)page(doc, 3u, there.offset);
    assert(mod_ibreader_work(mod) == 5000000u);
    clock_us += 4999999u;
    assert(mod_ibreader_work(mod) == 1u && card.places == 1u);
    clock_us += 1u;
    assert(mod_ibreader_work(mod) == CART_WORK_IDLE && card.places == 2u);
    const cart_reader_page_t same = page(doc, 3u, there.offset).at; /* the same page again */
    assert(mod_ibreader_work(mod) == CART_WORK_IDLE && card.places == 2u);
    check_progress(same, 2u, false);
    /* Closing is, and so is another book. */
    (void)page(doc, 3u, 0u);
    drv_drop(doc);
    assert(mod_ibreader_work(mod) == CART_WORK_IDLE && card.places == 3u);
    doc = open_book("book.epub");
    assert(is_at(doc, 3u, 0u));
    (void)page(doc, 3u, there.offset);
    const cart_handle_t other = open_book("short.epub");
    assert(card.places == 4u && is_at(other, 0u, 0u));
    (void)page(other, 1u, 0u);
    (void)page(doc, 3u, there.offset); /* in turns */
    assert(card.places == 5u);
    drv_drop(other);
    (void)page(doc, 3u, 0u);
    (void)page(doc, 3u, there.offset);
    drv_drop(doc);
    mod_ibreader_hold(mod, true); /* about to sleep */
    assert(card.places == 6u);
    finish();

    /* After a start: what is missing is converted from there on. Then from the whole. */
    for (uint32_t i = 0u; i < 2u; ++i) {
        boot(true);
        doc = open_book("book.epub");
        assert(is_at(doc, 3u, there.offset));
        while (state(doc, 0u).ready == (i == 0u ? 1u : 0u)) assert(mod_ibreader_work(mod) == CART_WORK_NOW);
        assert(state(doc, 3u).chapter == CART_READER_CHAPTER_READY);
        all_work();
        drv_drop(doc);
        assert(card.places == 0u);
        doc = open_book("short.epub");
        assert(is_at(doc, 1u, 0u));
        finish();
    }

    /* A book that needs no conversion. Read to its end, and not any more. */
    clear_shelf();
    boot(true);
    doc = open_book("book.epub");
    all_work();
    finish();
    each_file("/.cartos/books", copy_it, NULL);
    boot(true);
    doc = open_book("plain.ikb");
    (void)page(doc, 2u, 0u);
    finish();
    boot(true);
    doc = open_book("plain.ikb");
    assert(is_at(doc, 2u, 0u));
    (void)page(doc, 5u, UINT32_MAX);
    finish();
    const progress_t *p = progress();
    assert(p->data[AT_QUOTE + le(p->data + 90, 2u) + 4u] == 1u);
    boot(true);
    (void)page(open_book("plain.ikb"), 2u, 0u);
    finish();
    p = progress();
    assert(p->data[AT_QUOTE + le(p->data + 90, 2u) + 4u] == 0u);
}

/* The text is no longer what it was: what the page began with says where it is. */
static void test_place_moved(void)
{
    clear_shelf();
    boot(true);
    cart_handle_t doc = open_book("book.epub");
    const cart_reader_loc_t there = page(doc, 3u, UINT32_MAX).at.start;
    finish();
    const progress_t good = *progress();
    static const struct {
        uint32_t chapter;
        int32_t  by; /* the offset is wrong by */
        bool     found;
    } c[] = {{3u, 0, true}, {3u, 40, true}, {3u, -700, true}, {2u, 9, true}, {4u, 0, true}, {5u, 0, true},
             {1u, 0, true}, {0u, 0, false}, {99u, 0, false}};
    for (uint32_t i = 0u; i < sizeof(c) / sizeof(c[0]); ++i) {
        progress_t p = good;
        set32(p.data + AT_UID, c[i].chapter);
        set32(p.data + AT_CHAPTER, c[i].chapter);
        set32(p.data + AT_OFFSET, there.offset + (uint32_t)c[i].by);
        set32(p.data + AT_CRC, 1u);
        set32(p.data + AT_PARTS, 3000u);
        rewrite(&p, true);
        boot(true);
        doc = open_book("book.epub");
        const cart_reader_loc_t at = left_at(doc);
        const cart_reader_loc_t about = page(doc, at.chapter, at.offset).at.start;
        const bool found = about.chapter == 3u && about.offset == there.offset;
        if (c[i].found) assert(found);
        else if (c[i].chapter == 0u) assert(!found && about.chapter != 0u); /* as far into the book */
        finish();
    }
    /* A chapter that now has another number goes by its name, and fields to come do not matter. */
    progress_t p = good;
    set32(p.data + AT_CHAPTER, 1u);
    p.data[p.n] = 77u;
    p.data[p.n + 1u] = 0u;
    p.data[p.n + 2u] = 3u;
    p.data[p.n + 3u] = 0u;
    p.n += 7u;
    set32(p.data + 32, (uint32_t)p.n - 36u);
    rewrite(&p, true);
    boot(true);
    assert(is_at(open_book("book.epub"), 3u, there.offset));
    finish();
    /* Of two fields with one tag the first counts. A number of another length is none. */
    p = good;
    memmove(p.data + 48, p.data + 40, p.n - 40u);
    set32(p.data + 52, 1u); /* the second number of the chapter */
    p.n += 8u;
    set32(p.data + 32, (uint32_t)p.n - 36u);
    p.data[38] = (uint8_t)(p.data[38] + 8u);
    for (uint32_t i = 0u; i < 2u; ++i) {
        p.data[42] = (uint8_t)(4u + i);
        rewrite(&p, true);
        boot(true);
        assert(is_at(open_book("book.epub"), i == 0u ? 3u : 0u, i == 0u ? there.offset : 0u));
        finish();
    }
    /* What a later version has written stays as it is. */
    for (uint32_t i = 0u; i < 3u; ++i) {
        p = good;
        if (i == 0u) p.data[4] = 2u;
        if (i == 1u) p.data[10] = 1u;
        if (i == 2u) { /* more than can be read */
            memset(p.data + p.n, 0, 500u - p.n);
            p.n = 500u;
        }
        rewrite(&p, true);
        boot(true);
        doc = open_book("book.epub");
        assert(is_at(doc, 0u, 0u));
        (void)page(doc, 4u, 0u);
        finish();
        const progress_t *kept = progress();
        assert(card.places == 0u && kept->n == p.n && memcmp(kept->data, p.data, p.n) == 0);
    }
    /* Another style shows the same place. Leafing on from there is what moves it. */
    p = good;
    rewrite(&p, true);
    boot(true);
    doc = open_book("book.epub");
    assert(is_at(doc, 3u, there.offset));
    tall = H * 2u;
    assert(page(doc, 3u, there.offset).at.start.offset < there.offset);
    tall = H;
    drv_drop(doc);
    all_work();
    assert(card.places == 0u && is_at(open_book("book.epub"), 3u, there.offset));
    finish();
    /* What is damaged, or cut off anywhere, is not believed. */
    for (size_t n = 0u; n <= good.n; n += n < good.n - 1u ? 9u : 1u) {
        p = good;
        p.n = n > 32u ? n : 33u;
        if (n >= good.n) p.n = good.n;
        rewrite(&p, n < good.n);
        boot(true);
        assert(is_at(open_book("book.epub"), 0u, 0u));
        finish();
        if (n >= good.n) break;
        if (n + 9u > good.n) n = good.n - 1u;
    }
}

static void test_broken_chapter(void)
{
    clear_shelf();
    make_book("broken.epub", (gen_epub_t){.broken = true});
    for (uint32_t i = 0u; i < 2u; ++i) { /* while it is converted, and afterwards */
        boot(true);
        const cart_handle_t doc = open_book("broken.epub");
        all_work();
        const cart_reader_state_t s = state(doc, 5u);
        assert(i != 0u || (s.failed == 1u && s.ready == 5u && s.chapter == CART_READER_CHAPTER_FAILED));
        assert(page(doc, 2u, 0u).err == CART_OK);
        const shown_t gone = page(doc, 5u, 0u);
        assert(gone.err == CART_OK && (gone.at.flags & CART_READER_PAGE_LAST) != 0u);
        assert(shelf().ikb == 1u);
        finish();
    }
}

/* Every call to the card fails, once or from then on. The book can be read all
 * the same, and a later opening completes the work. */
static void test_card_failures(void)
{
    for (uint32_t mode = 0u; mode < 2u; ++mode) {
        bool reached_end = false;
        for (uint32_t n = 1u; !reached_end; ++n) {
            assert(n < STEPS);
            clear_shelf();
            boot(true);
            card.fail_at = n;
            card.for_good = mode == 1u;
            card.err = mode == 1u ? CART_ERR_QUOTA : CART_ERR_IO;
            const cart_handle_t doc = open_book("book.epub");
            all_work();
            reached_end = card.fail_at != 0u && card.books == 1u;
            assert(state(doc, 0u).parts == CART_READER_PARTS);
            for (uint32_t i = 0u; i < 3u; ++i) assert(page(doc, i, 0u).err == CART_OK);
            assert(page(doc, 1u, 0u).look == reference.page[1].look);
            card.fail_at = 0u;
            finish();
            assert(shelf().tmp == 0u);
            boot(true);
            (void)open_book("book.epub");
            all_work();
            assert(shelf().ikb == 1u && shelf().dirs == 1u);
            finish();
        }
    }
}

/* Every allocation fails once. */
static void test_heap_failures(void)
{
    bool reached_end = false;
    for (uint32_t n = 1u; !reached_end; n += n < 150u ? 1u : 7u) {
        assert(n < 20000u);
        clear_shelf();
        boot(true);
        heap_fail = n;
        cart_handle_t doc = CART_HANDLE_INVALID;
        const cart_err_t err = try_open("book.epub", &doc);
        assert(err == CART_OK || err == CART_ERR_NOMEM);
        if (err != CART_OK) doc = open_book("book.epub");
        const shown_t s = page(doc, 1u, 0u);
        assert(s.err == CART_OK || s.err == CART_ERR_NOMEM);
        all_work();
        reached_end = heap_fail != 0u;
        heap_fail = 0u;
        assert(page(doc, 1u, 0u).look == reference.page[1].look);
        drv_drop(doc);
        doc = open_book("book.epub");
        all_work();
        assert(shelf().ikb == 1u && state(doc, 0u).failed == 0u);
        assert(page(doc, 1u, 0u).look == reference.page[1].look);
        finish();
    }
}

static void flip(const char *path, long at)
{
    FILE *f = fopen(path, "r+b");
    assert(f && fseek(f, at, SEEK_SET) == 0);
    const int c = fgetc(f);
    assert(c != EOF && fseek(f, at, SEEK_SET) == 0 && fputc(c ^ 0x10, f) != EOF && fclose(f) == 0);
}

/* What is on the card is not what was written there. */
static void test_damaged(void)
{
    for (long at = 0; at < 120; at += 5) {
        clear_shelf();
        boot(true);
        const cart_handle_t doc = open_book("book.epub");
        while (state(doc, 0u).ready < 3u) (void)mod_ibreader_work(mod);
        finish();
        flip(shelf().first, at);
        boot(true);
        look(open_book("book.epub"), &now);
        same(&reference, &now);
        all_work();
        assert(shelf().ikb == 1u);
        finish();
        flip(shelf().first, at);
        boot(true);
        look(open_book("book.epub"), &now);
        same(&reference, &now);
        all_work();
        assert(shelf().ikb == 1u);
        finish();
    }
    /* In the text of the finished book: an error once, and made again. */
    struct stat st;
    assert(stat(shelf().first, &st) == 0);
    flip(shelf().first, st.st_size - 20);
    boot(true);
    cart_handle_t doc = open_book("book.epub");
    assert(page(doc, 1u, 0u).err == CART_OK && page(doc, 5u, 0u).err == CART_ERR_FAULT);
    drv_drop(doc);
    assert(shelf().ikb == 0u);
    doc = open_book("book.epub");
    look(doc, &now);
    same(&reference, &now);
    finish();
}

/* Closed or left at any time, with a thread of its own. */
static void test_worker(void)
{
    cart_worker_t worker;
    assert(cart_worker_init(&worker) == CART_OK);
    clear_shelf();
    boot_as(1u * MIB, true, (cart_notify_t){cart_worker_notify, &worker});
    assert(cart_worker_start(&worker, mod_ibreader_work, mod) == CART_OK);
    threaded = true;
    for (uint32_t i = 0u; i < 60u; ++i) {
        if (i % 10u == 9u) clear_shelf();
        assert(start_open("book.epub") == CART_OK);
        while (!drv_result(0u)->done) nap_us(50);
        assert(drv_result(0u)->err == CART_OK);
        const cart_handle_t d = drv_result(0u)->handle;
        nap_us(i * 150u);
        if (i % 3u == 0u) {
            const shown_t s = page(d, i % CHAPTERS, 0u);
            assert(s.err == CART_OK);
        }
        if (i % 2u) drv_drop(d);
        else drv_launch(i % 4u ? "home" : "b");
        while (mod_ibreader_busy(mod)) nap_us(50);
    }
    cart_host_shutdown(env.host);
    cart_worker_deinit(&worker);
    threaded = false;
    finish();
}

/* ---- Books of one's own ---- */

static double seconds(void)
{
    struct timespec t;
    assert(clock_gettime(CLOCK_MONOTONIC, &t) == 0);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

static int try_book(const char *path, uint32_t doc_bytes)
{
    clear_shelf();
    char link_to[512];
    (void)snprintf(link_to, sizeof(link_to), "%s/mine.epub", root);
    FILE *in = fopen(path, "rb"), *out = fopen(link_to, "wb");
    assert(in && out);
    static uint8_t buf[65536];
    size_t n, size = 0u;
    while ((n = fread(buf, 1u, sizeof(buf), in)) != 0u) size += fwrite(buf, 1u, n, out);
    assert(fclose(in) == 0 && fclose(out) == 0);
    boot_as(doc_bytes, true, (cart_notify_t){0});
    cart_handle_t doc = CART_HANDLE_INVALID;
    double t = seconds(), worst = 0.0;
    const cart_err_t err = try_open("mine.epub", &doc);
    printf("%s\n  %zu KiB, open %d in %.0f ms", path, size / 1024u, (int)err, (seconds() - t) * 1e3);
    if (err == CART_OK) {
        t = seconds();
        for (bool more = true; more;) {
            const double one = seconds();
            more = mod_ibreader_work(mod) == CART_WORK_NOW;
            if (seconds() - one > worst) worst = seconds() - one;
        }
        const cart_reader_state_t s = state(doc, 0u);
        struct stat st = {0};
        const count_t c = shelf();
        if (c.ikb == 1u) assert(stat(c.first, &st) == 0);
        printf(", %u chapters, %u failed, %.0f ms, longest step %.0f ms, %u file of %lld KiB", (unsigned)s.chapters,
               (unsigned)s.failed, (seconds() - t) * 1e3, worst * 1e3, (unsigned)c.ikb, (long long)st.st_size / 1024);
        uint32_t bad = 0u;
        for (uint32_t i = 0u; i < s.chapters; ++i) bad += page(doc, i, 0u).err != CART_OK;
        printf(", %u chapters do not show", (unsigned)bad);
    }
    printf("\n");
    finish();
    return 0;
}

int main(int argc, char **argv)
{
    strcpy(root, "/tmp/cartos-epub.XXXXXX");
    assert(mkdtemp(root));
    for (int i = 1; i < argc; ++i) (void)try_book(argv[i], 1u * MIB);
    if (argc == 1) {
        make_book("book.epub", (gen_epub_t){0});
        test_without_a_card();
        test_from_start_to_end();
        test_asked_for_first();
        test_place();
    test_place_moved();
        test_broken_chapter();
        test_goes_on();
        test_card_failures();
        test_heap_failures();
        test_damaged();
        test_worker();
    }
    each_file("", unlink_it, NULL);
    assert(rmdir(root) == 0);
    return 0;
}
