/* reader v1 on the real ibreader: turning through a whole book both ways,
 * budgets, prefetch, cancellation and damaged input. */
#include "nap.h"
#include "cart_posix.h"
#include "cart_reader_v1.h"
#include "cart_soft_panel.h"
#include "driver.h"
#include "mod_ibreader.h"
#include "rdr_priv.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define W 480u
#define H 640u

typedef struct {
    hl_env_t       *env;
    pthread_mutex_t mu;
    uint32_t        fail_at; /* this allocation from now fails, 0 = none */
} heap_t;

static hl_env_t           env;
static heap_t             heap;
static cart_posix_files_t files;
static mod_ibreader_t    *mod;
static cart_service_t     svc;

static void *heap_alloc(void *ctx, size_t n)
{
    heap_t *h = (heap_t *)ctx;
    if (h->fail_at != 0u && --h->fail_at == 0u) return NULL;
    return hl_alloc(h->env, n);
}
static void heap_free(void *ctx, void *p) { hl_free(((heap_t *)ctx)->env, p); }
static uint64_t heap_now(void *ctx) { (void)ctx; return 0u; }
static void heap_lock(void *ctx) { assert(pthread_mutex_lock(&((heap_t *)ctx)->mu) == 0); }
static void heap_unlock(void *ctx) { assert(pthread_mutex_unlock(&((heap_t *)ctx)->mu) == 0); }

static void boot(uint32_t app_bytes, uint32_t doc_bytes, cart_notify_t notify)
{
    hl_init(&env, &drv_registry, "home", "home");
    env.cfg.memory.max_app_host_bytes = app_bytes;
    env.cfg.memory.app_pool_bytes = 2u * app_bytes;
    hl_create(&env);
    heap = (heap_t){.env = &env};
    assert(pthread_mutex_init(&heap.mu, NULL) == 0);
    const cart_sys_hal_t sys = {
        .ctx = &heap, .alloc_fn = heap_alloc, .free_fn = heap_free, .now_us = heap_now,
        .lock_fn = heap_lock, .unlock_fn = heap_unlock
    };
    assert(cart_posix_files_init(&files, BOOK_DIR) == CART_OK);
    const mod_ibreader_cfg_t cfg = {
        .sys = &sys, .files = cart_posix_files_interface(&files), .notify = notify, .doc_bytes = doc_bytes
    };
    assert(mod_ibreader_create(&cfg, &mod) == CART_OK);
    svc = mod_ibreader_service(mod);
    hl_register(&env, &svc, NULL);
    drv_begin(&env, CART_READER_SERVICE);
    hl_start(&env, "home");
}

static void finish(void)
{
    cart_host_shutdown(env.host);
    assert(mod_ibreader_destroy(mod) == CART_OK);
    cart_posix_files_deinit(&files);
    hl_finish(&env);
    assert(pthread_mutex_destroy(&heap.mu) == 0);
}

static void work(void)
{
    while (mod_ibreader_work(mod) == CART_WORK_NOW) {}
}

/* ---- Requests ---- */

static cart_err_t start_open(uint32_t slot, const char *uri)
{
    uint8_t req[128];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    const cart_reader_source_t src = {
        .kind = CART_READER_SOURCE_URI, .uri = (const uint8_t *)uri, .uri_len = (uint16_t)strlen(uri)
    };
    cart_reader_source_encode(&w, &src);
    assert(!w.bad);
    return drv_start(slot, CART_READER_OP_OPEN, req, w.len);
}

static cart_err_t try_open(const char *uri, cart_handle_t *doc)
{
    const cart_err_t err = start_open(0u, uri);
    if (err != CART_OK) return err;
    work();
    const drv_result_t *r = drv_result(0u);
    assert(r->done);
    *doc = r->handle;
    return r->err;
}

static cart_handle_t open_book(const char *uri)
{
    cart_handle_t doc = CART_HANDLE_INVALID;
    assert(try_open(uri, &doc) == CART_OK && doc != CART_HANDLE_INVALID);
    return doc;
}

static cart_err_t start_render(uint32_t slot, cart_handle_t doc, cart_reader_loc_t at, uint8_t format)
{
    uint8_t req[CART_READER_RENDER_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    const cart_reader_render_t q = {
        .doc = doc, .at = at, .width = W, .height = H, .format = format, .hint = CART_REFRESH_QUALITY
    };
    cart_reader_render_encode(&w, &q);
    return drv_start(slot, CART_READER_OP_RENDER, req, w.len);
}

typedef struct {
    cart_err_t                 err;
    cart_handle_t              handle;
    const cart_surface_desc_t *surface;
    cart_reader_page_t         at;
} shown_t;

static shown_t answer(uint32_t slot)
{
    const drv_result_t *r = drv_result(slot);
    assert(r->done);
    shown_t s = {.err = r->err, .handle = r->handle};
    if (r->err != CART_OK) {
        assert(r->handle == CART_HANDLE_INVALID);
        return s;
    }
    s.surface = (const cart_surface_desc_t *)cart_handle_get(env.host, r->handle, CART_TYPE_SURFACE);
    assert(s.surface && cart_surface_valid(s.surface) && s.surface->refresh_hint == CART_REFRESH_QUALITY);
    assert(cart_reader_page_decode(r->payload, r->len, &s.at));
    return s;
}

static shown_t render_as(cart_handle_t doc, cart_reader_loc_t at, uint8_t format)
{
    const cart_err_t err = start_render(1u, doc, at, format);
    if (err != CART_OK) return (shown_t){.err = err};
    work();
    return answer(1u);
}

static shown_t render(cart_handle_t doc, uint32_t chapter, uint32_t offset)
{
    return render_as(doc, (cart_reader_loc_t){chapter, offset}, CART_PIX_I1);
}

static cart_err_t prefetch(cart_handle_t doc)
{
    static uint32_t turn; /* two may be under way */
    uint8_t req[4];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, doc);
    return drv_start(4u + turn++ % 4u, CART_READER_OP_PREFETCH, req, w.len);
}

static cart_err_t style(cart_handle_t doc, uint16_t px, uint16_t margin)
{
    uint8_t req[CART_READER_STYLE_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    const cart_reader_style_t s = {.font_px = px, .line_percent = 150u, .margin_x = margin, .margin_y = margin};
    cart_reader_style_encode(&w, doc, &s);
    return drv_call(CART_READER_OP_SET_STYLE, req, w.len, NULL, NULL);
}

static uint32_t progress(cart_handle_t doc, cart_reader_loc_t *at)
{
    uint8_t req[4], resp[12];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, doc);
    size_t len = sizeof(resp);
    assert(drv_call(CART_READER_OP_GET_PROGRESS, req, 4u, resp, &len) == CART_OK && len == 12u);
    cart_rd_t r = cart_rd_init(resp, len);
    *at = cart_reader_loc_decode(&r);
    return cart_rd_u32(&r);
}

static cart_reader_loc_t resolve(cart_handle_t doc, uint32_t parts)
{
    uint8_t req[8], resp[8];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_pair_encode(&w, doc, parts);
    size_t len = sizeof(resp);
    assert(drv_call(CART_READER_OP_RESOLVE, req, 8u, resp, &len) == CART_OK);
    cart_rd_t r = cart_rd_init(resp, len);
    return cart_reader_loc_decode(&r);
}

static uint32_t used(void)
{
    cart_mem_stats_t st;
    assert(cart_mem_snapshot(cart_host_memory(env.host), &st) == CART_OK);
    assert(st.active.reserved_bytes == 0u);
    return st.active.committed_bytes;
}

static bool same(cart_reader_loc_t a, cart_reader_loc_t b) { return a.chapter == b.chapter && a.offset == b.offset; }

static uint32_t dark(const cart_surface_desc_t *s)
{
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < s->pixel_bytes; ++i) n += s->pixels[i] != 0xFFu;
    return n;
}

static const cart_notify_t quiet = {0};

/* ---- Tests ---- */

static void test_open(void)
{
    boot(4u * MIB, 1u * MIB, quiet);
    cart_handle_t doc = CART_HANDLE_INVALID;
    assert(try_open("none.ikb", &doc) == CART_ERR_NOT_FOUND && doc == CART_HANDLE_INVALID);
    assert(try_open("../" BOOK, &doc) == CART_ERR_DENIED);
    assert(try_open("junk.ikb", &doc) == CART_ERR_FAULT);
    assert(try_open("short.ikb", &doc) == CART_ERR_FAULT);
    assert(used() == 0u);
    doc = open_book(BOOK);
    assert(used() == 1u * MIB);
    const drv_result_t *r = drv_result(0u);
    uint32_t chapters = 0u, entries = 0u;
    assert(cart_reader_pair_decode(r->payload, r->len, &chapters, &entries));
    assert(chapters == 12u && entries == 12u);

    /* Bad requests are refused at once and cost nothing. */
    assert(render(doc, 12u, 0u).err == CART_ERR_INVALID);
    assert(render_as(doc, (cart_reader_loc_t){0u, 0u}, CART_PIX_RGB565).err == CART_ERR_INVALID);
    assert(render(doc + 1000u, 0u, 0u).err == CART_ERR_NOT_FOUND);
    assert(prefetch(doc) == CART_ERR_INVALID);
    assert(style(doc, 24u, 230u) == CART_OK && render(doc, 0u, 0u).err == CART_ERR_INVALID);
    assert(used() == 1u * MIB);

    /* Contents, in pieces. */
    uint32_t offset = 0u, seen = 0u;
    for (;;) {
        uint8_t req[CART_READER_TOC_REQ_SIZE];
        cart_wr_t w = cart_wr_init(req, sizeof(req));
        cart_reader_toc_req_encode(&w, &(cart_reader_toc_req_t){.doc = doc, .offset = offset, .limit = 5u});
        assert(drv_start(3u, CART_READER_OP_GET_TOC, req, w.len) == CART_OK);
        work();
        r = drv_result(3u);
        assert(r->done && r->err == CART_OK);
        cart_reader_toc_head_t head;
        assert(cart_reader_toc_head_decode(r->payload, r->len, &head));
        const cart_blob_desc_t *b = (const cart_blob_desc_t *)cart_handle_get(env.host, r->handle, CART_TYPE_BLOB);
        assert(b && b->len == (uint32_t)head.count * CART_READER_TOC_SIZE);
        cart_rd_t rd = cart_rd_init(b->data, b->len);
        for (uint32_t i = 0u; i < head.count; ++i, ++seen) {
            cart_reader_toc_t t;
            assert(cart_reader_toc_decode(&rd, &t) && t.at.chapter == seen && t.at.offset == 0u);
            if (seen == 10u) assert(strcmp(t.title, "第十一章 渡口") == 0);
        }
        drv_drop(r->handle);
        offset = head.next_offset;
        if (head.end) break;
        assert(head.count == 5u);
    }
    assert(seen == 12u && used() == 1u * MIB);
    drv_drop(doc);
    assert(used() == 0u);
    finish();
}

/* Forward to the end, then back: the same pages in reverse. */
static uint32_t walk(const char *book, uint16_t px, bool ahead)
{
    static cart_reader_loc_t pages[4096];
    boot(4u * MIB, 1u * MIB, quiet);
    const cart_handle_t doc = open_book(book);
    assert(style(doc, px, 20u) == CART_OK);
    uint32_t n = 0u, before = 0u;
    shown_t s = render(doc, 0u, 0u);
    assert(s.err == CART_OK && (s.at.flags & CART_READER_PAGE_FIRST) != 0u && same(s.at.prev, s.at.start));
    for (;;) {
        assert(n < 4096u);
        assert(n == 0u || s.at.start.chapter > pages[n - 1u].chapter ||
               (s.at.start.chapter == pages[n - 1u].chapter && s.at.start.offset > pages[n - 1u].offset));
        pages[n++] = s.at.start;
        cart_reader_loc_t at;
        const uint32_t parts = progress(doc, &at);
        assert(same(at, s.at.start) && parts >= before);
        before = parts;
        const cart_reader_loc_t next = s.at.next;
        const bool last = (s.at.flags & CART_READER_PAGE_LAST) != 0u;
        if (ahead) {
            assert(prefetch(doc) == CART_OK);
            work();
        }
        assert(used() <= 1u * MIB + 2u * (W / 8u * H + 512u)); /* one shown, one ahead */
        drv_drop(s.handle);
        if (last) break;
        s = render(doc, next.chapter, next.offset);
        assert(s.err == CART_OK && same(s.at.start, next));
    }
    assert(before == CART_READER_PARTS);

    s = render(doc, 11u < pages[n - 1u].chapter ? 11u : pages[n - 1u].chapter, UINT32_MAX);
    for (uint32_t i = n; i-- > 0u;) {
        assert(s.err == CART_OK && same(s.at.start, pages[i]));
        const cart_reader_loc_t prev = s.at.prev;
        const bool first = (s.at.flags & CART_READER_PAGE_FIRST) != 0u;
        drv_drop(s.handle);
        assert(first == (i == 0u));
        if (!first) s = render(doc, prev.chapter, prev.offset);
    }
    finish();
    return n;
}

static void test_prefetch_is_the_same_page(void)
{
    boot(4u * MIB, 1u * MIB, quiet);
    const cart_handle_t doc = open_book(BOOK);
    shown_t a = render(doc, 0u, 0u);
    assert(a.err == CART_OK && dark(a.surface) > 500u);
    shown_t direct = render(doc, a.at.next.chapter, a.at.next.offset);
    const uint32_t one = (used() - 1u * MIB) / 2u;
    drv_drop(a.handle);
    a = render(doc, 0u, 0u);
    assert(prefetch(doc) == CART_OK);
    work();
    assert(used() == 1u * MIB + 3u * one); /* shown, kept by the test, ahead */
    assert(start_render(1u, doc, a.at.next, CART_PIX_I1) == CART_OK);
    assert(used() == 1u * MIB + 3u * one); /* no new page */
    work();
    shown_t ahead = answer(1u);
    assert(ahead.surface != direct.surface && same(ahead.at.start, direct.at.start) &&
           same(ahead.at.prev, direct.at.prev) && same(ahead.at.next, direct.at.next));
    assert(memcmp(ahead.surface->pixels, direct.surface->pixels, direct.surface->pixel_bytes) == 0);

    /* A wrong guess, overtaken before it was drawn, and one with another size. */
    assert(prefetch(doc) == CART_OK && prefetch(doc) == CART_OK);
    assert(start_render(1u, doc, (cart_reader_loc_t){3u, 0u}, CART_PIX_I1) == CART_OK);
    assert(used() == 1u * MIB + 4u * one);
    work();
    const shown_t jump = answer(1u);
    assert(jump.err == CART_OK && jump.at.start.chapter == 3u);
    assert(used() == 1u * MIB + 4u * one);
    assert(prefetch(doc) == CART_OK);
    work();
    const shown_t grey = render_as(doc, jump.at.next, CART_PIX_L8);
    assert(grey.err == CART_OK && used() == 1u * MIB + 4u * one + (uint32_t)grey.surface->pixel_bytes + one -
                                               (uint32_t)jump.surface->pixel_bytes);
    /* Pages outlive their document. */
    drv_drop(doc);
    assert(dark(jump.surface) > 500u);
    finish();
}

/* The three formats show the same page. */
static void test_formats(void)
{
    boot(4u * MIB, 1u * MIB, quiet);
    const cart_handle_t doc = open_book("sample.ikb");
    const shown_t l8 = render_as(doc, (cart_reader_loc_t){1u, 0u}, CART_PIX_L8);
    const shown_t i4 = render_as(doc, (cart_reader_loc_t){1u, 0u}, CART_PIX_I4);
    const shown_t i1 = render_as(doc, (cart_reader_loc_t){1u, 0u}, CART_PIX_I1);
    assert(l8.err == CART_OK && i4.err == CART_OK && i1.err == CART_OK);
    uint32_t differ = 0u, ink = 0u;
    for (uint32_t y = 0u; y < H; ++y) {
        for (uint32_t x = 0u; x < W; ++x) {
            const int32_t a = l8.surface->pixels[y * l8.surface->stride + x];
            const uint8_t pair = i4.surface->pixels[y * i4.surface->stride + x / 2u];
            const int32_t b = (x % 2u ? pair & 15u : pair >> 4u) * 17;
            const int32_t c = (i1.surface->pixels[y * i1.surface->stride + x / 8u] >> (7u - x % 8u) & 1u) * 255;
            assert(a - b <= 17 && b - a <= 17);
            ink += a < 64;
            differ += (a < 64 && c != 0) || (a > 192 && c == 0);
        }
    }
    assert(ink > 2000u && differ < ink / 20u); /* dithered pictures may */
    /* A chapter the book lacks is a page of its own, and turning goes on. */
    const shown_t missing = render(doc, 2u, 100u);
    assert(missing.err == CART_OK && same(missing.at.start, (cart_reader_loc_t){2u, 0u}) &&
           same(missing.at.next, (cart_reader_loc_t){3u, 0u}));
    finish();
}

static void test_style_and_progress(void)
{
    boot(4u * MIB, 1u * MIB, quiet);
    const cart_handle_t doc = open_book(BOOK);
    cart_reader_loc_t at;
    assert(progress(doc, &at) == 0u && same(at, (cart_reader_loc_t){0u, 0u}));
    /* A location stays on its page whatever the type size. */
    const cart_reader_loc_t here = {5u, 20000u};
    for (uint16_t px = 16u; px <= 48u; px = (uint16_t)(px + 8u)) {
        assert(style(doc, px, 24u) == CART_OK);
        const shown_t s = render(doc, here.chapter, here.offset);
        assert(s.err == CART_OK && s.at.start.chapter == 5u && s.at.start.offset <= here.offset);
        assert(s.at.next.offset > here.offset);
        drv_drop(s.handle);
    }
    for (uint32_t parts = 0u; parts <= CART_READER_PARTS; parts += 250u) {
        const cart_reader_loc_t to = resolve(doc, parts);
        const shown_t s = render(doc, to.chapter, to.offset);
        assert(s.err == CART_OK);
        const uint32_t back = progress(doc, &at);
        assert(back <= parts + 1u || (s.at.flags & CART_READER_PAGE_LAST) != 0u);
        assert(back + 400u >= parts);
        const shown_t again = render(doc, at.chapter, at.offset);
        assert(same(again.at.start, s.at.start));
        drv_drop(s.handle);
        drv_drop(again.handle);
    }
    finish();
}

static void test_quota_keeps_the_page(void)
{
    const uint32_t page = W / 8u * H;
    boot(1u * MIB + page + page / 2u, 1u * MIB, quiet);
    const cart_handle_t doc = open_book(BOOK);
    const shown_t a = render(doc, 0u, 0u);
    assert(a.err == CART_OK);
    static uint8_t copy[W / 8u * H];
    memcpy(copy, a.surface->pixels, sizeof(copy));
    assert(render(doc, 1u, 0u).err == CART_ERR_QUOTA);
    assert(prefetch(doc) == CART_ERR_QUOTA);
    assert(memcmp(copy, a.surface->pixels, sizeof(copy)) == 0);
    drv_drop(a.handle);
    assert(render(doc, 1u, 0u).err == CART_OK);
    finish();
}

/* The long chapter does not fit this budget, the short ones do. */
static void test_small_budget(void)
{
    boot(4u * MIB, 160u * KIB, quiet);
    const cart_handle_t doc = open_book(BOOK);
    const shown_t a = render(doc, 4u, 0u);
    assert(a.err == CART_OK);
    assert(render(doc, 5u, 0u).err == CART_ERR_QUOTA);
    const shown_t b = render(doc, 4u, 0u), c = render(doc, 6u, 0u);
    assert(b.err == CART_OK && c.err == CART_OK);
    assert(memcmp(a.surface->pixels, b.surface->pixels, a.surface->pixel_bytes) == 0);
    finish();
}

/* Every allocation fails once. */
static void test_heap_failures(void)
{
    bool reached_end = false;
    for (uint32_t n = 1u; !reached_end; ++n) {
        assert(n < 200u);
        boot(4u * MIB, 1u * MIB, quiet);
        heap.fail_at = n;
        cart_handle_t doc = CART_HANDLE_INVALID;
        cart_err_t err = try_open("sample.ikb", &doc);
        if (err == CART_OK) {
            const shown_t a = render(doc, 1u, 0u);
            err = a.err;
            if (err == CART_OK) err = render(doc, 3u, 0u).err;
        }
        reached_end = heap.fail_at != 0u;
        heap.fail_at = 0u;
        assert(err == CART_OK || err == CART_ERR_NOMEM);
        if (doc == CART_HANDLE_INVALID) doc = open_book("sample.ikb");
        assert(render(doc, 1u, 0u).err == CART_OK); /* nothing is broken for good */
        finish();
    }
}

static void test_blob(void)
{
    FILE *f = fopen(BOOK_DIR "/sample.ikb", "rb");
    static uint8_t data[8192];
    assert(f);
    static cart_blob_desc_t blob;
    blob = (cart_blob_desc_t){data, (uint32_t)fread(data, 1u, sizeof(data), f)};
    assert(fclose(f) == 0 && blob.len > 2000u && blob.len < sizeof(data));
    boot(4u * MIB, 1u * MIB, quiet);
    const cart_handle_t h = cart_handle_create(env.host, CART_TYPE_BLOB, CART_SCOPE_APP, &blob, NULL, NULL);
    uint8_t req[8];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_source_encode(&w, &(cart_reader_source_t){.kind = CART_READER_SOURCE_BLOB, .blob = h});
    assert(drv_start(0u, CART_READER_OP_OPEN, req, w.len) == CART_OK);
    drv_drop(h);
    memset(data, 0, sizeof(data)); /* the call took a copy */
    work();
    const drv_result_t *r = drv_result(0u);
    assert(r->err == CART_OK && used() == 1u * MIB + blob.len);
    assert(render(r->handle, 1u, 0u).err == CART_OK);
    finish();
}

/* Damage anywhere must end in an error or a page, never in a crash. */
static void test_damage(void)
{
    static uint8_t good[8192], bad[8192];
    FILE *f = fopen(BOOK_DIR "/sample.ikb", "rb");
    assert(f);
    const size_t n = fread(good, 1u, sizeof(good), f);
    assert(fclose(f) == 0);
    boot(4u * MIB, 1u * MIB, quiet);
    static cart_blob_desc_t blob;
    for (size_t i = 0u; i < n; i += 7u) {
        memcpy(bad, good, n);
        bad[i] ^= (uint8_t)(1u << (i % 8u));
        blob = (cart_blob_desc_t){bad, (uint32_t)n};
        const cart_handle_t h = cart_handle_create(env.host, CART_TYPE_BLOB, CART_SCOPE_APP, &blob, NULL, NULL);
        uint8_t req[8];
        cart_wr_t w = cart_wr_init(req, sizeof(req));
        cart_reader_source_encode(&w, &(cart_reader_source_t){.kind = CART_READER_SOURCE_BLOB, .blob = h});
        assert(drv_start(0u, CART_READER_OP_OPEN, req, w.len) == CART_OK);
        drv_drop(h);
        work();
        const cart_handle_t doc = drv_result(0u)->handle;
        if (doc == CART_HANDLE_INVALID) continue;
        for (uint32_t ch = 0u; ch < 4u; ++ch) {
            const shown_t s = render(doc, ch, 0u);
            if (s.err == CART_OK) drv_drop(s.handle);
        }
        drv_drop(doc);
    }
    assert(used() == 0u);
    finish();
}

/* Queued work dies with its application, a running job ends on its own. */
static void test_unload(void)
{
    boot(4u * MIB, 1u * MIB, quiet);
    const cart_handle_t doc = open_book(BOOK);
    const shown_t a = render(doc, 0u, 0u);
    a.surface->retain(a.surface); /* the display is still reading */
    assert(prefetch(doc) == CART_OK);
    assert(start_render(1u, doc, a.at.next, CART_PIX_I1) == CART_OK);
    assert(start_render(3u, doc, a.at.start, CART_PIX_I1) == CART_OK);
    assert(start_open(0u, BOOK) == CART_OK);
    assert(mod_ibreader_busy(mod));
    drv_launch("b");
    assert(!mod_ibreader_busy(mod) && used() == 0u);
    cart_mem_stats_t st;
    assert(cart_mem_snapshot(cart_host_memory(env.host), &st) == CART_OK);
    assert(st.app_pool.committed_bytes > W / 8u * H && st.app_pool.committed_bytes < W / 8u * H + 1024u);
    assert(dark(a.surface) > 500u && mod_ibreader_destroy(mod) == CART_ERR_BUSY);
    a.surface->release(a.surface);
    finish();

    cart_worker_t worker;
    assert(cart_worker_init(&worker) == CART_OK);
    boot(4u * MIB, 1u * MIB, (cart_notify_t){cart_worker_notify, &worker});
    assert(cart_worker_start(&worker, mod_ibreader_work, mod) == CART_OK);
    for (uint32_t i = 0u; i < 60u; ++i) {
        assert(start_open(0u, BOOK) == CART_OK);
        while (!drv_result(0u)->done) nap_us(50);
        const cart_handle_t d = drv_result(0u)->handle;
        assert(start_render(1u, d, (cart_reader_loc_t){5u, 0u}, CART_PIX_I4) == CART_OK);
        assert(prefetch(d) == CART_OK);
        assert(start_render(3u, d, (cart_reader_loc_t){6u, 0u}, CART_PIX_I4) == CART_OK);
        nap_us(i * 40u);
        drv_launch(i % 2u ? "home" : "b");
        assert(used() == 0u);
    }
    cart_host_shutdown(env.host);
    cart_worker_deinit(&worker);
    finish();
}

static void test_png(void)
{
    cart_soft_panel_t panel;
    assert(cart_soft_panel_init(&panel, 40u, 30u, CART_PIX_L8) == CART_OK);
    for (uint32_t i = 0u; i < 1200u; ++i) panel.pixels[i] = (uint8_t)(i * 31u);
    char path[] = "/tmp/cartos-png-XXXXXX";
    const int fd = mkstemp(path);
    assert(fd >= 0 && cart_soft_panel_save_png(&panel, path) == CART_OK);
    uint8_t *png = (uint8_t *)malloc(65536u);
    assert(png);
    const ssize_t n = pread(fd, png, 65536u, 0);
    assert(n > 0 && close(fd) == 0 && unlink(path) == 0);

    hl_init(&env, &drv_registry, "home", "home");
    rdr_budget_t budget = {.sys = &env.cfg.sys, .limit = 256u * KIB};
    atomic_init(&budget.cancelled, false);
    const rd_image_decoder_t dec = rdr_image_decoder(&budget);
    rd_bitmap_t out;
    assert(dec.decode(dec.ctx, NULL, png, (size_t)n, 0u, 0u, &out) == IKB_OK);
    assert(out.width == 40u && out.height == 30u && budget.used > 0u);
    for (uint32_t i = 0u; i < 1200u; ++i) assert(out.pixels[i] == panel.pixels[i]);
    dec.release(dec.ctx, &out);
    assert(budget.used == 0u);
    for (size_t limit = 0u; limit < 8192u; limit += 97u) { /* too little room is no crash */
        budget.limit = limit;
        if (dec.decode(dec.ctx, NULL, png, (size_t)n, 0u, 0u, &out) == IKB_OK) dec.release(dec.ctx, &out);
        assert(budget.used == 0u);
    }
    assert(env.live_allocs == 0u);
    free(png);
    cart_soft_panel_deinit(&panel);
}

int main(void)
{
    test_open();
    assert(walk("sample.ikb", 28u, false) >= 4u);
    assert(walk(BOOK, 24u, true) > 60u);
    (void)walk(BOOK, 40u, false);
    test_prefetch_is_the_same_page();
    test_formats();
    test_style_and_progress();
    test_quota_keeps_the_page();
    test_small_budget();
    test_heap_failures();
    test_blob();
    test_damage();
    test_unload();
    test_png();
    return 0;
}
