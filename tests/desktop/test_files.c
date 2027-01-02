#include "driver.h"
#include "mod_files.h"

#include <stdio.h>

#define BYTES 2048u

static hl_env_t env;
static mod_files_t *mod;
static const char *const *names; /* directories end in '/' */
static uint32_t many;            /* that many made-up names instead */
static cart_err_t scan_err;
static char asked[64];
static const char *types = "mp3 wav";

static cart_err_t scan(void *ctx, const char *uri, size_t len, bool (*each)(void *, const char *, bool), void *to)
{
    (void)ctx;
    (void)snprintf(asked, sizeof(asked), "%.*s", (int)len, uri);
    char name[300];
    for (uint32_t i = 0u; i < many; ++i) {
        (void)snprintf(name, sizeof(name), "%u.mp3", (i * 7919u) % many);
        if (!each(to, name, false)) return CART_OK;
    }
    for (const char *const *n = names; many == 0u && *n; ++n) {
        const size_t size = strlen(*n);
        const bool is_dir = size != 0u && (*n)[size - 1u] == '/';
        (void)snprintf(name, sizeof(name), "%.*s", (int)(size - (is_dir ? 1u : 0u)), *n);
        if (!each(to, name, is_dir)) return CART_OK;
    }
    return scan_err;
}

static cart_err_t open_dir(const char *uri, cart_files_info_t *info)
{
    static uint8_t req[CART_FILES_OPEN_MAX];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_files_open_encode(&w, types, uri, strlen(uri));
    assert(!w.bad);
    const cart_err_t err = drv_start(0u, CART_FILES_OP_OPEN, req, w.len);
    if (err != CART_OK) return err;
    assert(mod_files_tick(mod));
    assert(!mod_files_tick(mod));
    const drv_result_t *r = drv_result(0u);
    assert(r->done);
    assert(r->err != CART_OK || cart_files_info_decode(r->payload, r->len, info));
    return r->err;
}

/* Items as one line of text. */
static cart_err_t list(uint32_t offset, uint16_t limit, size_t cap, cart_files_head_t *h, char *text)
{
    static uint8_t resp[512];
    uint8_t req[CART_FILES_REQ_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_files_req_encode(&w, offset, limit);
    size_t len = cap;
    const cart_err_t err = drv_call(CART_FILES_OP_LIST, req, sizeof(req), resp, &len);
    text[0] = '\0';
    if (err != CART_OK) return err;
    cart_rd_t r = cart_rd_init(resp, len);
    assert(cart_files_head_decode(&r, h) && h->next_offset == offset + h->count);
    for (uint16_t i = 0u; i < h->count; ++i) {
        cart_files_item_t it;
        assert(cart_files_item_decode(&r, &it));
        const size_t at = strlen(text);
        (void)snprintf(text + at, 256u - at, "%.*s%s|", it.len, it.name, it.kind == CART_FILES_DIR ? "/" : "");
    }
    assert(cart_rd_done(&r));
    return CART_OK;
}

static void charged(uint32_t bytes)
{
    cart_mem_stats_t m;
    assert(cart_mem_snapshot(cart_host_memory(env.host), &m) == CART_OK);
    assert(m.app_pool.reserved_bytes == 0u && m.app_pool.committed_bytes == bytes);
}

static void test_order(void)
{
    static const char *const all[] = {
        "b10.mp3", "B2.MP3", "b002.mp3", "a.wav", "cover.jpg", ".hidden.mp3", "._a.wav", "mp3", ".mp3", "歌.mp3",
        "bad\xff.mp3", "z/", "Live 11/", "live 2/", ".git/", "2b.mp3", "10a.mp3", "a.mp3", "", NULL
    };
    names = all;
    char text[256];
    cart_files_head_t h;
    assert(list(0u, 1u, 512u, &h, text) == CART_ERR_NOT_FOUND);
    charged(0u);
    cart_files_info_t info;
    assert(open_dir("", &info) == CART_OK && asked[0] == '\0' && info.count == 11u && info.flags == 0u);
    charged(BYTES);
    assert(list(0u, 100u, 512u, &h, text) == CART_OK && h.flags == CART_FILES_PAGE_END);
    assert(strcmp(text, "live 2/|Live 11/|z/|2b.mp3|10a.mp3|a.mp3|a.wav|B2.MP3|b002.mp3|b10.mp3|歌.mp3|") == 0);

    assert(list(3u, 2u, 512u, &h, text) == CART_OK && h.flags == 0u && strcmp(text, "2b.mp3|10a.mp3|") == 0);
    assert(list(3u, 100u, 8u + 8u + 8u, &h, text) == CART_OK && h.count == 1u && h.flags == 0u);
    assert(list(3u, 1u, 8u + 7u, &h, text) == CART_ERR_OVERFLOW);
    assert(list(3u, 1u, 7u, &h, text) == CART_ERR_OVERFLOW);
    assert(list(99u, 1u, 512u, &h, text) == CART_OK && h.count == 0u && h.flags == CART_FILES_PAGE_END);
    assert(list(0u, 0u, 512u, &h, text) == CART_ERR_INVALID);
}

static cart_err_t find(const char *name, uint32_t *at)
{
    uint8_t resp[4];
    size_t len = sizeof(resp);
    const cart_err_t err = drv_call(CART_FILES_OP_FIND, (const uint8_t *)name, strlen(name), resp, &len);
    cart_rd_t r = cart_rd_init(resp, len);
    if (err == CART_OK) *at = cart_rd_u32(&r);
    return err;
}

static void test_types(void)
{
    static const char *const all[] = {
        "a.epub", "b.EPUB", "c.ikb", "d.epub.txt", "epub", ".epub", "x.pub", "e.mp3", "README", "sub/", "sub.epub/",
        "System Volume Information/", "$RECYCLE.BIN/", "cartos/", "cartos2/", NULL
    };
    names = all;
    char text[256];
    cart_files_head_t h;
    cart_files_info_t info;
    types = "epub ikb";
    assert(open_dir("", &info) == CART_OK && list(0u, 100u, 512u, &h, text) == CART_OK);
    assert(strcmp(text, "cartos2/|sub/|sub.epub/|a.epub|b.EPUB|c.ikb|") == 0);
    uint32_t at = 0u;
    assert(find("b.EPUB", &at) == CART_OK && at == 4u && find("sub", &at) == CART_OK && at == 1u);
    assert(open_dir("below", &info) == CART_OK && info.count == 7u && find("cartos", &at) == CART_OK);
    assert(open_dir("", &info) == CART_OK && info.count == 6u && find("cartos", &at) == CART_ERR_NOT_FOUND);
    assert(find("b.epub", &at) == CART_ERR_NOT_FOUND && find("e.mp3", &at) == CART_ERR_NOT_FOUND);
    assert(find("", &at) == CART_ERR_INVALID);
    types = "";
    assert(open_dir("", &info) == CART_OK && info.count == 12u); /* all but the hidden one */
    types = "mp3 wav";
    static const char *const bad[] = {" a", "a ", "a  b", ".mp3", "MP3", "a/b", "歌"};
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        uint8_t req[16] = {(uint8_t)strlen(bad[i])};
        memcpy(req + 1, bad[i], strlen(bad[i]));
        assert(drv_start(0u, CART_FILES_OP_OPEN, req, 1u + strlen(bad[i])) == CART_ERR_INVALID);
    }
}

static void test_limits(void)
{
    char text[256];
    cart_files_head_t h;
    cart_files_info_t info;
    many = 1000u;
    assert(open_dir("a/b", &info) == CART_OK && strcmp(asked, "a/b") == 0);
    assert(info.flags == CART_FILES_TRUNCATED && info.count > BYTES / 13u && info.count < BYTES / 9u);
    uint32_t last = 0u;
    for (uint32_t i = 0u; i < info.count; ++i) {
        assert(list(i, 1u, 512u, &h, text) == CART_OK && h.count == 1u);
        unsigned v = 0u;
        assert(sscanf(text, "%u", &v) == 1 && (i == 0u || v > last));
        last = v;
    }
    charged(BYTES);
    many = 0u;
    static const char *const none[] = {NULL};
    names = none;
    assert(open_dir("", &info) == CART_OK && info.count == 0u && info.flags == 0u);
    assert(list(0u, 1u, 512u, &h, text) == CART_OK && h.flags == CART_FILES_PAGE_END);
    scan_err = CART_ERR_IO; /* nothing old remains */
    assert(open_dir("", &info) == CART_ERR_IO && list(0u, 1u, 512u, &h, text) == CART_ERR_NOT_FOUND);
    scan_err = CART_OK;
    static uint8_t zero[CART_FILES_URI_MAX + 2u];
    size_t len = 8u;
    uint8_t resp[8];
    assert(drv_call(CART_FILES_OP_OPEN, zero, 1u, resp, &len) == CART_ERR_INVALID);
    assert(drv_start(0u, CART_FILES_OP_OPEN, zero, 2u) == CART_ERR_INVALID); /* a NUL */
    assert(drv_start(0u, CART_FILES_OP_OPEN, zero, 0u) == CART_ERR_INVALID);
    memset(zero + 1, 'a', sizeof(zero) - 1u);
    assert(drv_start(0u, CART_FILES_OP_OPEN, zero, sizeof(zero)) == CART_ERR_INVALID);
    len = 8u;
    assert(drv_call(9u, NULL, 0u, resp, &len) == CART_ERR_INVALID);
    assert(drv_start(0u, CART_FILES_OP_LIST, zero, 8u) == CART_ERR_INVALID);
}

static void test_async(void)
{
    static const char *const sample[] = {"b.mp3", "a.wav", NULL};
    names = sample;
    static uint8_t req[CART_FILES_OPEN_MAX];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_files_open_encode(&w, types, "sub", 3u);
    assert(!w.bad);
    assert(!mod_files_tick(NULL) && !mod_files_tick(mod));

    /* Pending until ticked; a second OPEN takes the place of the first. */
    asked[0] = '\0';
    assert(drv_start(0u, CART_FILES_OP_OPEN, req, w.len) == CART_OK);
    assert(asked[0] == '\0' && !drv_result(0u)->done);
    w = cart_wr_init(req, sizeof(req));
    cart_files_open_encode(&w, types, "up", 2u);
    assert(drv_start(1u, CART_FILES_OP_OPEN, req, w.len) == CART_OK);
    assert(asked[0] == '\0' && !drv_result(1u)->done);
    assert(mod_files_tick(mod) && !mod_files_tick(mod));
    assert(strcmp(asked, "up") == 0);
    assert(drv_result(0u)->done && drv_result(0u)->err == CART_ERR_STALE);
    const drv_result_t *r = drv_result(1u);
    cart_files_info_t info = {0u, 0u};
    assert(r->done && r->err == CART_OK && cart_files_info_decode(r->payload, r->len, &info) && info.count == 2u);
    charged(BYTES);

    /* Unloading while an OPEN is pending cancels it without scanning or leaking. */
    asked[0] = '\0';
    w = cart_wr_init(req, sizeof(req));
    cart_files_open_encode(&w, types, "gone", 4u);
    assert(drv_start(0u, CART_FILES_OP_OPEN, req, w.len) == CART_OK);
    drv_launch("b");
    charged(0u);
    assert(!mod_files_tick(mod) && asked[0] == '\0');
    assert(open_dir("after", &info) == CART_OK && strcmp(asked, "after") == 0 && info.count == 2u);
    charged(BYTES);

    /* Synchronous allocation failure leaves nothing pending or charged. */
    drv_launch("home");
    charged(0u);
    env.fail_allocs = 1u;
    assert(drv_start(0u, CART_FILES_OP_OPEN, req, w.len) == CART_ERR_NOMEM);
    charged(0u);
    assert(!mod_files_tick(mod));
    assert(open_dir("", &info) == CART_OK);
    charged(BYTES);
}

int main(void)
{
    hl_init(&env, &drv_registry, "home", "home");
    hl_create(&env);
    mod_files_t *l;
    mod_files_cfg_t cfg = {.sys = &env.cfg.sys, .dirs = {NULL, scan}, .bytes = 1000u};
    assert(mod_files_create(&cfg, &l) == CART_ERR_INVALID);
    cfg.bytes = BYTES;
    assert(mod_files_create(&cfg, &l) == CART_OK);
    mod = l;
    cart_service_t svc = mod_files_service(l);
    svc.memory.max_app_bytes = BYTES;
    hl_register(&env, &svc, NULL);
    drv_begin(&env, CART_FILES_SERVICE);
    hl_start(&env, "home");
    test_order();
    test_types();
    test_limits();
    test_async();
    charged(BYTES);
    drv_launch("b"); /* takes nothing over */
    charged(0u);
    cart_files_info_t info;
    assert(open_dir("", &info) == CART_OK);
    charged(BYTES);
    cart_host_shutdown(env.host);
    mod_files_destroy(l);
    hl_finish(&env);
    return 0;
}
