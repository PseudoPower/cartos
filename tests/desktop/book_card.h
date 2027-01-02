#ifndef CARTOS_TEST_BOOK_CARD_H
#define CARTOS_TEST_BOOK_CARD_H

/* A card with books on it that fails on demand, the reader service on top, and
 * an application that asks it for pages. For one test program each. */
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
static char               root[256];
static cart_book_api_t    books_of_others; /* for boot() */

static inline void *heap_alloc(void *ctx, size_t n)
{
    (void)ctx;
    if (heap_fail != 0u && --heap_fail == 0u) return NULL;
    return hl_alloc(&env, n);
}
static inline void heap_free(void *ctx, void *p) { (void)ctx; hl_free(&env, p); }
static uint64_t clock_us;
static inline uint64_t heap_now(void *ctx) { (void)ctx; return clock_us; }
static inline void heap_lock(void *ctx) { (void)ctx; assert(pthread_mutex_lock(&mu) == 0); }
static inline void heap_unlock(void *ctx) { (void)ctx; assert(pthread_mutex_unlock(&mu) == 0); }

/* ---- A card that fails on demand ---- */

static struct {
    cart_store_api_t to;
    uint32_t         fail_at; /* this call from now fails, 0 = none */
    bool             for_good;
    cart_err_t       err;
    uint32_t         chapters, books, places; /* finished under their names */
} card;

static inline bool broke(void)
{
    if (card.fail_at == 0u || --card.fail_at != 0u) return false;
    if (card.for_good) card.fail_at = 1u;
    return true;
}
static inline cart_err_t c_create(void *ctx, const char *path, size_t len, void **out)
{
    (void)ctx;
    return broke() ? card.err : card.to.create(card.to.ctx, path, len, out);
}
static inline cart_err_t c_write(void *ctx, void *file, uint64_t at, const void *src, size_t n)
{
    (void)ctx;
    return broke() ? card.err : card.to.write_at(card.to.ctx, file, at, src, n);
}
static inline cart_err_t c_finish(void *ctx, void *file, const char *name, size_t len)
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
static inline cart_err_t c_remove(void *ctx, const char *path, size_t len)
{
    (void)ctx;
    return card.to.remove(card.to.ctx, path, len);
}

/* ---- Files ---- */

static inline void each_file(const char *below, void (*fn)(const char *path, bool dir, void *ctx), void *ctx)
{
    char path[512];
    (void)snprintf(path, sizeof(path), "%.255s%.255s", root, below);
    DIR *d = opendir(path);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char sub[256], full[512];
        struct stat st;
        (void)snprintf(sub, sizeof(sub), "%.120s/%.130s", below, e->d_name);
        (void)snprintf(full, sizeof(full), "%.255s%.255s", root, sub);
        assert(lstat(full, &st) == 0);
        if (S_ISDIR(st.st_mode)) each_file(sub, fn, ctx);
        fn(full, S_ISDIR(st.st_mode), ctx);
    }
    (void)closedir(d);
}

static inline void unlink_it(const char *path, bool dir, void *ctx)
{
    (void)ctx;
    assert((dir ? rmdir(path) : unlink(path)) == 0);
}
static inline void clear_shelf(void)
{
    each_file("/.cartos", unlink_it, NULL);
    each_file("/cartos", unlink_it, NULL);
}

typedef struct {
    uint32_t ikc, loc, ikb, tmp, dirs;
    char     first[512]; /* an .ikc, else the .ikb */
} count_t;

static inline void count_it(const char *path, bool dir, void *ctx)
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
static inline count_t shelf(void)
{
    static count_t c;
    c = (count_t){0};
    each_file("/.cartos", count_it, &c);
    return c;
}

static inline void put(const char *name, const void *data, size_t n)
{
    char path[512];
    (void)snprintf(path, sizeof(path), "%s/%s", root, name);
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(data, 1u, n, f) == n && fclose(f) == 0);
}

static inline void make_book(const char *name, gen_epub_t g)
{
    static uint8_t data[GEN_EPUB_MAX];
    put(name, data, gen_epub(&g, data));
}

/* ---- Host ---- */

static uint8_t ids; /* the next 'random' number */
static inline void random_id(uint8_t *out, size_t n) { memset(out, ++ids, n); }
static inline uint64_t unix_s(void) { return 1ull << 32 | 1800000000u; }

static inline void boot_as(uint32_t doc_bytes, bool keep, cart_notify_t notify)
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
        .unix_s = unix_s, .random = random_id, .device_id = {0xA1u}, .books = books_of_others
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
static inline void boot(bool keep) { boot_as(1u * MIB, keep, (cart_notify_t){0}); }

static inline void finish(void)
{
    cart_host_shutdown(env.host);
    assert(mod_ibreader_destroy(mod) == CART_OK);
    cart_posix_files_deinit(&files);
    hl_finish(&env);
}

static bool threaded; /* the work is done elsewhere, and only there */

static inline void wait_for(uint32_t slot)
{
    while (threaded && !drv_result(slot)->done) nap_us(50);
    for (uint32_t i = 0u; !drv_result(slot)->done; ++i) {
        assert(i < 20u);
        (void)mod_ibreader_work(mod);
        (void)drv_result(slot);
    }
}

static inline void all_work(void)
{
    uint32_t n = 0u;
    while (mod_ibreader_work(mod) == CART_WORK_NOW) assert(++n < STEPS);
}

static inline cart_err_t start_open(const char *uri)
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

static inline cart_err_t try_open(const char *uri, cart_handle_t *doc)
{
    const cart_err_t err = start_open(uri);
    if (err != CART_OK) return err;
    wait_for(0u);
    *doc = drv_result(0u)->handle;
    return drv_result(0u)->err;
}

static inline cart_handle_t open_book(const char *uri)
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

static inline shown_t render(cart_handle_t doc, cart_reader_loc_t at)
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
static inline shown_t page(cart_handle_t doc, uint32_t chapter, uint32_t offset)
{
    return render(doc, (cart_reader_loc_t){chapter, offset});
}

static inline cart_reader_state_t state(cart_handle_t doc, uint32_t chapter)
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

/* ---- Numbers in files ---- */

static inline uint32_t le(const uint8_t *p, uint32_t n)
{
    uint32_t v = 0u;
    while (n-- != 0u) v = v << 8 | p[n];
    return v;
}
static inline void set32(uint8_t *p, uint32_t v)
{
    for (uint32_t i = 0u; i < 4u; ++i) p[i] = (uint8_t)(v >> 8u * i);
}
static inline uint32_t crc32_of(const uint8_t *p, size_t n)
{
    uint32_t c = UINT32_MAX;
    for (; n != 0u; --n) {
        c ^= *p++;
        for (uint32_t i = 0u; i < 8u; ++i) c = c >> 1 ^ (c & 1u ? 0xEDB88320u : 0u);
    }
    return ~c;
}

/* ---- Finding words ---- */

#define SEL 3u /* the slot for it */

static inline cart_reader_selection_t pick(cart_handle_t doc, cart_reader_select_t how, int x, int y)
{
    uint8_t req[CART_READER_SELECT_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_select_encode(&w, doc, how, (int16_t)x, (int16_t)y);
    assert(drv_start(SEL, CART_READER_OP_SELECT, req, w.len) == CART_OK);
    wait_for(SEL);
    cart_reader_selection_t s;
    const drv_result_t *r = drv_result(SEL);
    assert(r->err == CART_OK && cart_reader_selection_decode(r->payload, r->len, &s));
    return s;
}

static struct { int x, y; } spot;

/* A point on a word of this many bytes at this place. */
static inline cart_reader_selection_t word(cart_handle_t doc, uint32_t offset, uint32_t length)
{
    for (int y = 4; y < (int)H; y += 8) {
        for (int x = 4; x < (int)W; x += 6) {
            const cart_reader_selection_t s = pick(doc, CART_READER_SELECT_WORD, x, y);
            if (s.at.offset != offset || s.length != length || y < s.top || y >= s.bottom) continue;
            spot.x = x;
            spot.y = y;
            return s;
        }
    }
    assert(false);
    return (cart_reader_selection_t){0};
}

#endif
