/* weread v1 with a server made up in memory: an account from the code to the
 * logout, books chapter by chapter, what others say, and everything that may fail. */
#include "cart_posix.h"
#include "cart_weread_v1.h"
#include "driver.h"
#include "ikb/ikb_codec.h"
#include "ikb/ikb_chapter.h"
#include "mod_weread.h"
#include "pretend_weread.h"

#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#define DAY_MS 86400000

static hl_env_t           env;
static pthread_mutex_t    mu = PTHREAD_MUTEX_INITIALIZER;
static uint32_t           heap_fail; /* this allocation from now fails, 0 = none */
static uint64_t           clock_us;
static bool               card_full, no_picture;
static cart_posix_files_t files;
static cart_store_api_t   card;
static mod_weread_t      *mod;
static cart_service_t     svc;
static cart_book_api_t    books;
static pretend_weread_t   server;
static uint32_t           gen; /* of the application, as the service sees it */
static char               root[64];

static void *heap_alloc(void *ctx, size_t n)
{
    (void)ctx;
    if (heap_fail != 0u && --heap_fail == 0u) return NULL;
    return hl_alloc(&env, n);
}
static void heap_free(void *ctx, void *p) { (void)ctx; hl_free(&env, p); }

/* For libweread, which also wants blocks to grow. */
typedef union { size_t size; max_align_t align; } block_t;
static void *net_alloc(void *ctx, size_t n)
{
    block_t *b = (block_t *)heap_alloc(ctx, sizeof(*b) + n);
    if (b) b->size = n;
    return b ? b + 1 : NULL;
}
static void net_free(void *ctx, void *p) { if (p) heap_free(ctx, (block_t *)p - 1); }
static void *net_realloc(void *ctx, void *p, size_t n)
{
    void *q = net_alloc(ctx, n);
    if (!q || !p) return q;
    const size_t was = ((block_t *)p - 1)->size;
    memcpy(q, p, was < n ? was : n);
    net_free(ctx, p);
    return q;
}

static uint64_t heap_now(void *ctx) { (void)ctx; return clock_us; }
static void heap_lock(void *ctx) { (void)ctx; assert(pthread_mutex_lock(&mu) == 0); }
static void heap_unlock(void *ctx) { (void)ctx; assert(pthread_mutex_unlock(&mu) == 0); }

static cart_err_t c_create(void *ctx, const char *path, size_t len, void **out)
{
    (void)ctx;
    return card_full ? CART_ERR_IO : card.create(card.ctx, path, len, out);
}

static bool picture(void *ctx, const uint8_t *data, size_t len, uint16_t max, uint8_t *grey, uint16_t *side)
{
    (void)ctx;
    assert(len > 8u && memcmp(data, "\x89PNG", 4u) == 0 && max >= 20u);
    for (uint32_t i = 0u; i < 400u; ++i) grey[i] = i % 3u == 0u ? 0u : 255u;
    *side = 20u;
    return !no_picture;
}

static void remove_all(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        char path[1024];
        struct stat st;
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        assert(snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) < (int)sizeof(path) && lstat(path, &st) == 0);
        if (S_ISDIR(st.st_mode)) remove_all(path);
        else assert(unlink(path) == 0);
    }
    (void)closedir(d);
    if (strcmp(dir, root) != 0) assert(rmdir(dir) == 0);
}

/* A request of the shelf that is never answered, until somebody is in a hurry. */
static wr_err_t (*answer)(void *, const wr_http_req_t *, wr_http_on_header_cb, wr_http_on_body_cb, void *, wr_http_resp_t *);
static atomic_bool hangs, hanging;

static wr_err_t slow(void *ctx, const wr_http_req_t *q, wr_http_on_header_cb h, wr_http_on_body_cb d, void *c, wr_http_resp_t *r)
{
    if (!atomic_load(&hangs)) return answer(ctx, q, h, d, c, r);
    atomic_store(&hanging, true);
    while (!atomic_load(&server.cancelled)) (void)usleep(100);
    atomic_store(&hangs, false);
    return WR_ERR_ABORTED;
}

static void boot(void)
{
    hl_init(&env, &drv_registry, "home", "home");
    env.cfg.memory.max_app_host_bytes = 4u * MIB;
    env.cfg.memory.app_pool_bytes = 8u * MIB;
    hl_create(&env);
    const cart_sys_hal_t sys = {
        .alloc_fn = heap_alloc, .free_fn = heap_free, .now_us = heap_now, .lock_fn = heap_lock, .unlock_fn = heap_unlock
    };
    wr_hal_t net = pretend_weread_net(&server);
    net.malloc_fn = net_alloc;
    net.realloc_fn = net_realloc;
    net.free_fn = net_free;
    answer = net.http_request;
    net.http_request = slow;
    assert(cart_posix_files_init(&files, root) == CART_OK);
    card = cart_posix_store_interface(&files);
    cart_store_api_t store = card;
    store.create = c_create;
    const mod_weread_cfg_t cfg = {
        .sys = &sys, .net = &net, .cancel = pretend_weread_cancel, .root = root,
        .files = cart_posix_files_interface(&files), .store = store, .picture = picture
    };
    assert(mod_weread_create(&cfg, &mod) == CART_OK);
    svc = mod_weread_service(mod);
    books = mod_weread_books(mod);
    hl_register(&env, &svc, NULL);
    drv_begin(&env, CART_WEREAD_SERVICE);
    hl_start(&env, "home");
}

static void finish(void)
{
    mod_weread_stop(mod);
    assert(mod_weread_work(mod) == CART_WORK_IDLE);
    cart_host_shutdown(env.host);
    assert(mod_weread_destroy(mod) == CART_OK);
    cart_posix_files_deinit(&files);
    hl_finish(&env); /* and nothing is left */
}

/* Until there is nothing more to be done now. */
static uint32_t work(void)
{
    uint32_t wait, n = 0u;
    while ((wait = mod_weread_work(mod)) == CART_WORK_NOW) assert(++n < 200u);
    (void)hl_settle(&env);
    return wait;
}

static cart_weread_state_t state(void)
{
    uint8_t resp[CART_WEREAD_STATE_SIZE];
    size_t len = sizeof(resp);
    cart_weread_state_t s;
    assert(drv_call(CART_WEREAD_OP_GET_STATE, NULL, 0u, resp, &len) == CART_OK && cart_weread_state_decode(resp, len, &s));
    return s;
}

static cart_err_t ask(uint16_t op, const void *req, size_t len)
{
    const cart_err_t err = drv_start(0u, op, (const uint8_t *)req, len);
    if (err != CART_OK) return err;
    for (uint32_t n = 0u; !drv_result(0u)->done; ++n) {
        assert(n < 50u);
        (void)mod_weread_work(mod);
    }
    return drv_result(0u)->err;
}

static cart_err_t ask_numbers(uint16_t op, uint32_t n, uint32_t a, uint32_t b, uint32_t c)
{
    uint8_t req[12];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, a);
    cart_wr_u32(&w, b);
    cart_wr_u32(&w, c);
    return ask(op, req, 4u * n);
}

static cart_err_t tell(uint16_t op, uint32_t v)
{
    uint8_t req[4];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, v);
    return drv_call(op, req, w.len, NULL, NULL);
}

static cart_err_t fetch(uint32_t chapter) { return ask_numbers(CART_WEREAD_OP_FETCH, 1u, chapter, 0u, 0u); }
static cart_err_t open_book(const char *id) { return ask(CART_WEREAD_OP_OPEN, id, strlen(id)); }

/* The code is there: one question a second from now on. */
static cart_weread_login_t follow_code(void)
{
    for (uint32_t i = 0u; i < 10u; ++i) {
        const cart_weread_login_t now = state().login;
        if (now != CART_WEREAD_CODE && now != CART_WEREAD_SCANNED) return now;
        const uint32_t wait = work();
        assert(wait <= 1000000u || wait == CART_WORK_IDLE);
        clock_us += 1000000u;
    }
    assert(false);
    return CART_WEREAD_FAILED;
}

static void log_in(void)
{
    (void)state(); /* somebody has come */
    (void)work();
    assert(ask(CART_WEREAD_OP_LOGIN, NULL, 0u) == CART_OK);
    drv_drop(drv_result(0u)->handle);
    assert(follow_code() == CART_WEREAD_IN);
}

static void anew(void)
{
    remove_all(root);
    pretend_weread_init(&server);
    server.now_ms = 1767225600000;
    card_full = no_picture = false;
}

static cart_err_t item(uint32_t i, cart_weread_item_t *out)
{
    static uint8_t resp[CART_WEREAD_HEAD_SIZE + CART_WEREAD_ITEM_MAX];
    uint8_t req[CART_WEREAD_LIST_SIZE];
    uint16_t count;
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_weread_list_encode(&w, i, 1u);
    size_t len = sizeof(resp);
    const cart_err_t err = drv_call(CART_WEREAD_OP_LIST, req, w.len, resp, &len);
    if (err != CART_OK) return err;
    cart_rd_t r = cart_rd_init(resp, len);
    assert(cart_weread_head_decode(&r, &count) && count <= 1u);
    if (count == 0u) return CART_ERR_NOT_FOUND;
    assert(cart_weread_item_decode(&r, out) && cart_rd_done(&r));
    return CART_OK;
}

static void *open_for_reader(const char *id, cart_book_t *info)
{
    void *b = NULL;
    cart_err_t err = CART_ERR_DENIED;
    for (gen = 1u; gen < 64u && err == CART_ERR_DENIED; ++gen) err = books.open(books.ctx, gen, id, strlen(id), info, &b);
    --gen;
    assert(err == CART_OK && b);
    return b;
}

/* ---- Tests ---- */

static void test_login(void)
{
    anew();
    boot();
    assert(state().login == CART_WEREAD_STARTING);
    (void)work();
    assert(state().login == CART_WEREAD_OUT && !mod_weread_busy(mod));
    assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_ERR_DENIED && open_book("1001") == CART_ERR_DENIED);

    /* The picture of the code. */
    assert(ask(CART_WEREAD_OP_LOGIN, NULL, 0u) == CART_OK);
    const cart_handle_t h = drv_result(0u)->handle;
    const cart_surface_desc_t *s = (const cart_surface_desc_t *)cart_handle_get(env.host, h, CART_TYPE_SURFACE);
    assert(s && s->width == 20u && s->height == 20u && s->fmt == CART_PIX_I1 && (((const uint8_t *)s->pixels)[0] & 0xE0u) == 0x60u);
    assert(state().login == CART_WEREAD_CODE && mod_weread_busy(mod));

    /* Not asked about more often than once a second. */
    const uint32_t before = server.polls;
    (void)work();
    const uint32_t once = server.polls;
    (void)work();
    (void)work();
    assert(once <= before + 1u && server.polls == once);
    clock_us += 1000000u;
    (void)work();
    clock_us += 1000000u;
    (void)work();
    assert(state().login == CART_WEREAD_SCANNED);
    assert(follow_code() == CART_WEREAD_IN && strcmp(state().name, "测试读者") == 0);
    drv_drop(h);
    assert(drv_events(CART_EV_SERVICE) != 0u && drv_last(CART_EV_SERVICE)->arg0 == CART_WEREAD_NEWS_STATE);

    /* Another code, called off: the account stays. */
    assert(ask(CART_WEREAD_OP_LOGIN, NULL, 0u) == CART_OK);
    drv_drop(drv_result(0u)->handle);
    assert(drv_call(CART_WEREAD_OP_CANCEL_LOGIN, NULL, 0u, NULL, NULL) == CART_OK && state().login == CART_WEREAD_IN);
    assert(work() == CART_WORK_IDLE);
    finish();

    /* Known the next time; gone after a logout. */
    boot();
    (void)state();
    (void)work();
    assert(state().login == CART_WEREAD_IN && strcmp(state().name, "测试读者") == 0);
    assert(ask(CART_WEREAD_OP_LOGOUT, NULL, 0u) == CART_OK);
    assert(state().login == CART_WEREAD_OUT && state().name[0] == '\0');
    finish();
    boot();
    (void)state();
    (void)work();
    assert(state().login == CART_WEREAD_OUT);

    /* Refused on the phone, no connection, no sense, no picture. */
    server.refuse = true;
    assert(ask(CART_WEREAD_OP_LOGIN, NULL, 0u) == CART_OK);
    drv_drop(drv_result(0u)->handle);
    assert(follow_code() == CART_WEREAD_REFUSED);
    server.offline = true;
    assert(ask(CART_WEREAD_OP_LOGIN, NULL, 0u) == CART_ERR_IO);
    server.offline = false;
    server.garbage = true;
    assert(ask(CART_WEREAD_OP_LOGIN, NULL, 0u) == CART_ERR_FAULT);
    server.garbage = false;
    no_picture = true;
    assert(ask(CART_WEREAD_OP_LOGIN, NULL, 0u) == CART_ERR_FAULT && drv_result(0u)->handle == CART_HANDLE_INVALID);
    finish();
}

static void test_shelf(void)
{
    cart_weread_item_t e;
    anew();
    boot();
    log_in();
    assert(item(0u, &e) == CART_ERR_NOT_FOUND);
    assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_OK && state().books == 4u);
    bool seen = false;
    for (uint32_t i = 0u; i < 4u; ++i) {
        assert(item(i, &e) == CART_OK);
        const bool pdf = e.id_len == 4u && memcmp(e.id, "1004", 4u) == 0;
        assert(((e.flags & CART_WEREAD_BOOK_READABLE) == 0u) == pdf);
        seen = seen || (memcmp(e.id, "1001", 4u) == 0 && e.title_len == strlen("渡口夜话") && memcmp(e.title, "渡口夜话", e.title_len) == 0);
    }
    assert(seen && item(4u, &e) == CART_ERR_NOT_FOUND);

    /* What does not work leaves the shelf as it is. */
    server.offline = true;
    assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_ERR_IO);
    server.offline = false;
    server.garbage = true;
    assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_ERR_FAULT);
    server.garbage = false;
    assert(state().books == 4u && state().login == CART_WEREAD_IN);

    /* A token that has run out is renewed by itself, if it can be. */
    const uint32_t logins = server.asked[PRETEND_LOGIN];
    server.expired = true;
    assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_OK && server.asked[PRETEND_LOGIN] == logins + 1u);
    server.expired = server.banned = true;
    assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_ERR_DENIED);
    assert((state().flags & CART_WEREAD_EXPIRED) != 0u && state().login == CART_WEREAD_IN && state().books == 4u);
    server.expired = server.banned = false;
    assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_OK && (state().flags & CART_WEREAD_EXPIRED) == 0u);
    finish();

    /* It is there without a connection. */
    server.offline = true;
    boot();
    (void)state();
    (void)work();
    assert(state().books == 4u && item(0u, &e) == CART_OK);
    finish();
}

static void test_books(void)
{
    cart_book_t info;
    cart_book_chapter_t c;
    cart_book_part_t part;
    anew();
    boot();
    log_in();
    assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_OK);
    assert(fetch(0u) == CART_ERR_NOT_FOUND && tell(CART_WEREAD_OP_DOWNLOAD, 1u) == CART_ERR_NOT_FOUND);
    assert(open_book("nobody") == CART_ERR_NOT_FOUND && open_book("1004") == CART_ERR_VERSION);
    assert(open_book("1001") == CART_OK && state().chapters == 4u);
    void *b = open_for_reader("1001", &info);
    void *none = NULL;
    assert(info.chapters == 4u && info.chapter == 1u && !info.english && strncmp(info.id, "weread:1001:", 12u) == 0);
    assert(strcmp(info.title, "渡口夜话") == 0);
    assert(books.open(books.ctx, gen + 1u, "1001", 4u, &info, &none) == CART_ERR_DENIED); /* another application */
    assert(books.open(books.ctx, gen, "1002", 4u, &info, &none) == CART_ERR_NOT_FOUND);
    assert(mod_weread_destroy(mod) == CART_ERR_BUSY);

    books.chapter(books.ctx, b, 0u, &c);
    assert(!c.there && c.uid == 1u && strcmp(c.title, "第一夜") == 0 && books.part(books.ctx, b, 0u, &part) == CART_ERR_NOT_FOUND);
    server.offline = true;
    assert(fetch(0u) == CART_ERR_IO && state().failed == 0u);
    server.offline = false;
    assert(fetch(0u) == CART_OK);
    books.chapter(books.ctx, b, 0u, &c);
    assert(c.there && c.size != 0u && books.part(books.ctx, b, 0u, &part) == CART_OK && part.size != 0u);
    const uint32_t asked = server.asked[PRETEND_CHAPTER];
    assert(fetch(0u) == CART_OK && server.asked[PRETEND_CHAPTER] == asked);
    assert(fetch(3u) == CART_ERR_QUOTA && state().failed == 1u && state().err == CART_ERR_QUOTA);
    assert(fetch(4u) == CART_ERR_INVALID);

    /* The rest of it, and what cannot be had is passed over. */
    assert(tell(CART_WEREAD_OP_DOWNLOAD, 1u) == CART_OK && (state().flags & CART_WEREAD_DOWNLOADING) != 0u);
    (void)work();
    assert((state().flags & CART_WEREAD_DOWNLOADING) == 0u && state().ready == 3u && state().failed == 1u);

    /* A book may be read on while another is open. */
    assert(open_book("1002") == CART_OK && state().chapters == 2u);
    books.chapter(books.ctx, b, 0u, &c);
    assert(c.there);
    books.close(books.ctx, b);
    b = open_for_reader("1002", &info);
    assert(info.english);
    books.close(books.ctx, b);

    /* Without a connection a download stops, and can be taken up again. */
    assert(open_book("1003") == CART_OK);
    server.offline = true;
    assert(tell(CART_WEREAD_OP_DOWNLOAD, 1u) == CART_OK);
    (void)work();
    assert((state().flags & CART_WEREAD_DOWNLOADING) == 0u && state().err == CART_ERR_IO);
    server.offline = false;
    assert(tell(CART_WEREAD_OP_DOWNLOAD, 1u) == CART_OK);
    (void)work();
    assert(state().ready == 2u);
    finish();

    /* All of it is there the next time without asking. */
    server.offline = true;
    boot();
    (void)state();
    (void)work();
    assert(open_book("1001") == CART_OK && state().ready == 3u);
    finish();
}

typedef struct { cart_weread_page_t page; uint32_t first_len, first_replies, second_replies; } said_t;

static cart_err_t hear(uint16_t op, uint32_t mark, uint32_t a, uint32_t b, said_t *out)
{
    *out = (said_t){0};
    const cart_err_t err = ask_numbers(op, op == CART_WEREAD_OP_REPLIES ? 3u : 2u, mark, a, b);
    const drv_result_t *r = drv_result(0u);
    if (err != CART_OK) return err;
    assert(cart_weread_page_decode(r->payload, r->len, &out->page));
    const cart_blob_desc_t *d = (const cart_blob_desc_t *)cart_handle_get(env.host, r->handle, CART_TYPE_BLOB);
    assert(d);
    size_t at = 0u;
    for (uint32_t i = 0u; i < out->page.count; ++i) {
        cart_weread_thought_t t;
        assert(at + CART_WEREAD_THOUGHT_HEAD <= d->len &&
               cart_weread_thought_decode((const uint8_t *)d->data + at, CART_WEREAD_THOUGHT_HEAD, &t));
        at += CART_WEREAD_THOUGHT_HEAD;
        const size_t n = (size_t)t.author_len + t.to_len + t.text_len;
        assert(at + n <= d->len && t.author_len != 0u && t.text_len != 0u && cart_utf8_valid((const uint8_t *)d->data + at, n));
        at += n;
        if (i == 0u) out->first_len = t.text_len;
        if (i == 0u) out->first_replies = t.replies;
        if (i == 1u) out->second_replies = t.replies;
    }
    assert(at == d->len);
    drv_drop(r->handle);
    return CART_OK;
}

static cart_book_mark_t mark[8];

static void *ikb_get(void *ctx, size_t n) { (void)ctx; return malloc(n); }
static void ikb_give(void *ctx, void *p) { (void)ctx; free(p); }
static ikb_err_t f_read(void *ctx, uint64_t at, void *dst, size_t n)
{
    return fseek((FILE *)ctx, (long)at, SEEK_SET) == 0 && fread(dst, 1u, n, (FILE *)ctx) == n ? IKB_OK : IKB_ERR_IO;
}
static ikb_err_t f_size(void *ctx, uint64_t *out)
{
    const bool ok = fseek((FILE *)ctx, 0, SEEK_END) == 0;
    *out = ok ? (uint64_t)ftell((FILE *)ctx) : 0u;
    return ok ? IKB_OK : IKB_ERR_IO;
}

/* What the reader has to mark in chapter 0, which it asks with the text it has. */
static uint32_t marks_of(void *b)
{
    char path[1024];
    cart_book_part_t part;
    assert(books.part(books.ctx, b, 0u, &part) == CART_OK);
    (void)snprintf(path, sizeof(path), "%s/%s", root, part.path);
    FILE *f = fopen(path, "rb");
    const ikb_io_t io = {.ctx = f, .read_at = f_read, .get_size = f_size};
    const ikb_alloc_t alloc = {.alloc = ikb_get, .free = ikb_give};
    ikb_limits_t limits;
    ikb_limits_default(&limits);
    ikc_reader_t r;
    ikc_chapter_view_t v;
    void *owner = NULL;
    assert(f && ikc_open(&r, &io, &limits) == IKB_OK && ikc_load_meta_and_text(&r, &alloc, &alloc, &owner, &v) == IKB_OK);
    const uint32_t n = books.marks(books.ctx, b, 0u, v.text_size, ikb_crc32(v.text, v.text_size), mark, 8u);
    free(owner);
    assert(fclose(f) == 0);
    return n;
}

static void test_thoughts(void)
{
    cart_book_t info;
    said_t s;
    anew();
    boot();
    log_in();
    assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_OK && open_book("1001") == CART_OK && fetch(0u) == CART_OK);
    void *b = open_for_reader("1001", &info);

    /* First nothing, then news, then both. */
    const uint32_t rev = books.rev(books.ctx, b);
    assert((state().flags & CART_WEREAD_THOUGHTS) != 0u && marks_of(b) == 0u);
    (void)work();
    const cart_event_t *ev = drv_last(CART_EV_SERVICE);
    assert(ev && ev->arg0 == CART_WEREAD_NEWS_MARKS && ev->arg1 == 0 && books.rev(books.ctx, b) != rev);
    assert(marks_of(b) == 2u && mark[0].offset < mark[1].offset);
    assert(mark[0].length == strlen("渡船从来不等人，可是撑船的人会等。") && mark[1].length == strlen("灯一盏一盏灭了。"));
    assert(server.asked[PRETEND_UNDERLINES] == 1u && server.asked[PRETEND_THOUGHTS] == 0u);

    /* 23 of them in three pages, from two answers. */
    const uint32_t many = mark[0].handle, one = mark[1].handle;
    assert(hear(CART_WEREAD_OP_THOUGHTS, many, 0u, 0u, &s) == CART_OK);
    assert(s.page.count == 10u && s.page.total == 23u && s.page.next == 10u && s.first_replies == 0u && s.second_replies == 2u);
    assert(hear(CART_WEREAD_OP_THOUGHTS, many, 10u, 0u, &s) == CART_OK && s.page.count == 10u && s.page.next == 20u);
    assert(hear(CART_WEREAD_OP_THOUGHTS, many, 20u, 0u, &s) == CART_OK && s.page.count == 3u && s.page.next == 0u);
    assert(server.asked[PRETEND_THOUGHTS] == 2u);
    assert(hear(CART_WEREAD_OP_THOUGHTS, one, 0u, 0u, &s) == CART_OK && s.page.count == 1u && s.page.total == 1u);
    assert(hear(CART_WEREAD_OP_REPLIES, many, 1u, 0u, &s) == CART_OK && s.page.count == 2u && s.page.next == 0u);
    assert(hear(CART_WEREAD_OP_REPLIES, many, 99u, 0u, &s) == CART_ERR_NOT_FOUND);
    assert(hear(CART_WEREAD_OP_THOUGHTS, many + 100u, 0u, 0u, &s) == CART_ERR_NOT_FOUND);
    assert(hear(CART_WEREAD_OP_THOUGHTS, 0u, 0u, 0u, &s) == CART_ERR_INVALID);

    assert(marks_of(b) == 2u && mark[0].length == strlen("渡船从来不等人，可是撑船的人会等。")); /* not where the first thought is */

    /* Not shown if not wanted, and remembered. */
    assert(tell(CART_WEREAD_OP_SHOW_THOUGHTS, 0u) == CART_OK && marks_of(b) == 0u);
    (void)work();
    books.close(books.ctx, b);
    finish();
    boot();
    (void)state();
    (void)work();
    assert((state().flags & CART_WEREAD_THOUGHTS) == 0u && tell(CART_WEREAD_OP_SHOW_THOUGHTS, 1u) == CART_OK);

    /* Kept for a day, and for longer without a connection. */
    const uint32_t lines = server.asked[PRETEND_UNDERLINES], thoughts = server.asked[PRETEND_THOUGHTS];
    assert(open_book("1001") == CART_OK);
    b = open_for_reader("1001", &info);
    assert(marks_of(b) == 0u);
    (void)work();
    assert(marks_of(b) == 2u && hear(CART_WEREAD_OP_THOUGHTS, mark[0].handle, 10u, 0u, &s) == CART_OK && s.page.count == 10u);
    assert(server.asked[PRETEND_UNDERLINES] == lines && server.asked[PRETEND_THOUGHTS] == thoughts);
    server.now_ms += 2 * (int64_t)DAY_MS;
    server.offline = true;
    assert(hear(CART_WEREAD_OP_THOUGHTS, mark[0].handle, 0u, 0u, &s) == CART_OK && s.page.count == 10u && s.page.total == 23u);
    server.offline = false;
    assert(hear(CART_WEREAD_OP_THOUGHTS, mark[0].handle, 0u, 0u, &s) == CART_OK && s.page.count == 10u && s.page.next == 10u);
    assert(server.asked[PRETEND_THOUGHTS] == thoughts + 1u);
    books.close(books.ctx, b);

    /* One of them is gone on the server. */
    server.fewer = true;
    assert(open_book("1001") == CART_OK);
    b = open_for_reader("1001", &info);
    (void)marks_of(b);
    (void)work();
    assert(marks_of(b) == 1u && mark[0].length == strlen("灯一盏一盏灭了。") && server.asked[PRETEND_UNDERLINES] == lines + 1u);
    books.close(books.ctx, b);
    finish();
}

/* A place that is not quite right is put right by what the thoughts quote. More
 * replies than fit into one answer. */
static void test_quotes(void)
{
    cart_book_t info;
    said_t s;
    anew();
    server.moved = true;
    server.replies = 25u;
    boot();
    log_in();
    assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_OK && open_book("1001") == CART_OK && fetch(0u) == CART_OK);
    void *b = open_for_reader("1001", &info);
    (void)marks_of(b);
    (void)work();
    assert(marks_of(b) == 2u);
    const cart_book_mark_t was = mark[0];
    assert(hear(CART_WEREAD_OP_THOUGHTS, was.handle, 0u, 0u, &s) == CART_OK && s.second_replies == 25u);
    (void)work();
    assert(marks_of(b) == 2u && mark[0].offset == was.offset - 6u && mark[0].length == strlen("渡船从来不等人，可是撑船的人会等。"));
    uint32_t n = 0u, from = 0u;
    do {
        assert(hear(CART_WEREAD_OP_REPLIES, was.handle, 1u, from, &s) == CART_OK && s.page.total == 25u);
        n += s.page.count;
        from = s.page.next;
    } while (from != 0u);
    assert(n == 25u && server.asked[PRETEND_REPLIES] == 2u);
    books.close(books.ctx, b);
    finish();
}

/* A card that takes nothing, files of nonsense. */
static void spoil(const char *dir, const char *ending)
{
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        char path[1024];
        struct stat st;
        if (e->d_name[0] == '.') continue;
        assert(snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) < (int)sizeof(path) && lstat(path, &st) == 0);
        if (S_ISDIR(st.st_mode)) spoil(path, ending);
        else if (strlen(path) > 4u && strcmp(path + strlen(path) - 4u, ending) == 0) {
            FILE *f = fopen(path, "r+b");
            assert(f && fseek(f, 50, SEEK_SET) == 0 && fwrite("nonsense", 1u, 8u, f) == 8u && fclose(f) == 0);
        }
    }
    if (d) (void)closedir(d);
}

static void test_damage(void)
{
    cart_book_t info;
    said_t s;
    anew();
    boot();
    log_in();
    assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_OK && open_book("1001") == CART_OK && fetch(0u) == CART_OK);
    void *b = open_for_reader("1001", &info);
    card_full = true; /* shown all the same */
    (void)marks_of(b);
    (void)work();
    assert(marks_of(b) == 2u);
    card_full = false;
    books.close(books.ctx, b);
    finish();

    for (uint32_t i = 0u; i < 2u; ++i) {
        boot();
        (void)state();
        (void)work();
        assert(open_book("1001") == CART_OK);
        b = open_for_reader("1001", &info);
        (void)marks_of(b);
        (void)work();
        assert(marks_of(b) == 2u && hear(CART_WEREAD_OP_THOUGHTS, mark[0].handle, 0u, 0u, &s) == CART_OK && s.page.count == 10u);
        books.close(books.ctx, b);
        finish();
        spoil(root, ".ikt");
    }

    /* A chapter is made again from what came over the net. */
    spoil(root, ".ikc");
    server.offline = true;
    boot();
    (void)state();
    (void)work();
    cart_book_part_t part;
    assert(open_book("1001") == CART_OK);
    b = open_for_reader("1001", &info);
    const uint32_t ready = state().ready;
    assert(books.part(books.ctx, b, 0u, &part) == CART_ERR_NOT_FOUND && state().ready == ready - 1u);
    assert(fetch(0u) == CART_OK && books.part(books.ctx, b, 0u, &part) == CART_OK && state().ready == ready);
    /* So is one whose file is gone. */
    char path[1024];
    assert(snprintf(path, sizeof(path), "%s/%s", root, part.path) < (int)sizeof(path) && unlink(path) == 0);
    assert(books.part(books.ctx, b, 0u, &part) == CART_ERR_NOT_FOUND);
    assert(fetch(0u) == CART_OK && books.part(books.ctx, b, 0u, &part) == CART_OK);
    books.close(books.ctx, b);
    finish();
    /* A damaged list only takes longer. */
    spoil(root, ".lst");
    boot();
    (void)state();
    (void)work();
    assert(open_book("1001") == CART_OK && state().ready == ready);
    finish();
}

static void *worker(void *arg)
{
    for (uint32_t n = 0u; n < 200u && mod_weread_work(mod) == CART_WORK_NOW; ++n) { }
    return arg;
}

static cart_err_t fetch_during(uint32_t chapter)
{
    uint8_t req[4];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, chapter);
    return drv_start(1u, CART_WEREAD_OP_FETCH, req, w.len);
}

static void test_hurry(void)
{
    anew();
    boot();
    log_in();
    assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_OK);
    /* Only the first time the server is asked what is in the book. */
    assert(open_book("1001") == CART_OK && fetch(0u) == CART_OK && server.asked[PRETEND_CATALOG] == 1u);
    assert((state().flags & CART_WEREAD_CONTENTS) == 0u);
    const uint32_t shelf = server.asked[PRETEND_SHELF];
    pthread_t t;
    atomic_store(&hanging, false);
    atomic_store(&hangs, true);
    assert(drv_start(0u, CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_OK && pthread_create(&t, NULL, worker, NULL) == 0);
    while (!atomic_load(&hanging)) (void)usleep(100);
    assert(drv_start(1u, CART_WEREAD_OP_OPEN, (const uint8_t *)"1001", 4u) == CART_OK && pthread_join(t, NULL) == 0);
    (void)work();
    /* Both are done, the book first. */
    assert(drv_result(1u)->done && drv_result(1u)->err == CART_OK && drv_result(0u)->done && drv_result(0u)->err == CART_OK);
    assert(server.asked[PRETEND_SHELF] > shelf && server.asked[PRETEND_CATALOG] == 1u);

    /* Nor does a chapter wait for what others say about another, which comes later. */
    cart_book_t info;
    void *b = open_for_reader("1001", &info);
    atomic_store(&hanging, false);
    atomic_store(&hangs, true);
    assert(marks_of(b) == 0u && pthread_create(&t, NULL, worker, NULL) == 0);
    while (!atomic_load(&hanging)) (void)usleep(100);
    const uint32_t underlines = server.asked[PRETEND_UNDERLINES];
    assert(fetch_during(1u) == CART_OK && pthread_join(t, NULL) == 0);
    (void)work();
    assert(drv_result(1u)->done && drv_result(1u)->err == CART_OK);
    assert(server.asked[PRETEND_UNDERLINES] > underlines && marks_of(b) == 2u);
    books.close(books.ctx, b);
    finish();

    /* More chapters than are known here: opened at once, and asked for once. */
    server.more = true;
    boot();
    (void)state();
    (void)work();
    assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_OK && open_book("1001") == CART_OK);
    assert(state().chapters == 4u && server.asked[PRETEND_CATALOG] == 1u);
    (void)work();
    assert(server.asked[PRETEND_CATALOG] == 2u);
    assert(open_book("1001") == CART_OK && work() == CART_WORK_IDLE && server.asked[PRETEND_CATALOG] == 2u);
    finish();
}

/* Whatever allocation fails: no crash, nothing lost, and the next try works. */
static void test_memory(void)
{
    cart_book_t info;
    said_t s;
    for (uint32_t at = 1u; at < 400u; ++at) {
        anew();
        boot();
        log_in();
        heap_fail = at;
        (void)ask(CART_WEREAD_OP_REFRESH, NULL, 0u);
        (void)open_book("1001");
        (void)fetch(0u);
        heap_fail = 0u;
        assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_OK && open_book("1001") == CART_OK && fetch(0u) == CART_OK);
        void *b = open_for_reader("1001", &info);
        heap_fail = at;
        (void)marks_of(b);
        (void)work();
        (void)hear(CART_WEREAD_OP_THOUGHTS, 1u, 0u, 0u, &s);
        heap_fail = 0u;
        assert(tell(CART_WEREAD_OP_SHOW_THOUGHTS, 1u) == CART_OK); /* another try */
        (void)marks_of(b);
        (void)work();
        assert(marks_of(b) == 2u && hear(CART_WEREAD_OP_THOUGHTS, mark[0].handle, 0u, 0u, &s) == CART_OK && s.page.count == 10u);
        books.close(books.ctx, b);
        finish();
    }
    for (uint32_t at = 1u; at < 30u; ++at) {
        anew();
        boot();
        heap_fail = at;
        (void)state();
        (void)work();
        if (ask(CART_WEREAD_OP_LOGIN, NULL, 0u) == CART_OK) drv_drop(drv_result(0u)->handle);
        heap_fail = 0u;
        log_in();
        finish();
    }
}

/* Another application takes over while something is under way. */
static void test_leave(void)
{
    cart_book_t info;
    void *b = NULL;
    anew();
    boot();
    log_in();
    assert(ask(CART_WEREAD_OP_REFRESH, NULL, 0u) == CART_OK && open_book("1001") == CART_OK);
    b = open_for_reader("1001", &info);
    books.close(books.ctx, b);
    assert(tell(CART_WEREAD_OP_DOWNLOAD, 1u) == CART_OK);
    assert(drv_start(0u, CART_WEREAD_OP_LOGIN, NULL, 0u) == CART_OK);
    drv_launch("b");
    assert(!mod_weread_busy(mod) && books.open(books.ctx, gen, "1001", 4u, &info, &b) == CART_ERR_DENIED);
    (void)work();
    assert((state().flags & CART_WEREAD_DOWNLOADING) == 0u && state().login == CART_WEREAD_IN);
    finish();
}

int main(void)
{
    strcpy(root, "/tmp/cartos-weread.XXXXXX");
    assert(mkdtemp(root));
    test_login();
    test_shelf();
    test_books();
    test_thoughts();
    test_quotes();
    test_damage();
    test_hurry();
    test_leave();
    test_memory();
    remove_all(root);
    assert(rmdir(root) == 0);
    return 0;
}
