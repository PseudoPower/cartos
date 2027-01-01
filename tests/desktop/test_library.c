#include "driver.h"
#include "mod_library.h"

#include <stdio.h>

#define BYTES 2048u

static hl_env_t env;
static const char *const *names; /* directories end in '/' */
static uint32_t many;            /* that many made-up names instead */
static cart_err_t scan_err;
static char asked[64];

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

static cart_err_t open_dir(const char *uri, cart_library_info_t *info)
{
    uint8_t resp[CART_LIBRARY_INFO_SIZE];
    size_t len = sizeof(resp);
    const cart_err_t err = drv_call(CART_LIBRARY_OP_OPEN, (const uint8_t *)uri, strlen(uri), resp, &len);
    assert(err != CART_OK || cart_library_info_decode(resp, len, info));
    return err;
}

/* Items as one line of text. */
static cart_err_t list(uint32_t offset, uint16_t limit, size_t cap, cart_library_head_t *h, char *text)
{
    static uint8_t resp[512];
    uint8_t req[CART_LIBRARY_REQ_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_library_req_encode(&w, offset, limit);
    size_t len = cap;
    const cart_err_t err = drv_call(CART_LIBRARY_OP_LIST, req, sizeof(req), resp, &len);
    text[0] = '\0';
    if (err != CART_OK) return err;
    cart_rd_t r = cart_rd_init(resp, len);
    assert(cart_library_head_decode(&r, h) && h->next_offset == offset + h->count);
    for (uint16_t i = 0u; i < h->count; ++i) {
        cart_library_item_t it;
        assert(cart_library_item_decode(&r, &it));
        const size_t at = strlen(text);
        (void)snprintf(text + at, 256u - at, "%.*s%s|", it.len, it.name, it.kind == CART_LIBRARY_DIR ? "/" : "");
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
    cart_library_head_t h;
    assert(list(0u, 1u, 512u, &h, text) == CART_ERR_NOT_FOUND);
    charged(0u);
    cart_library_info_t info;
    assert(open_dir("", &info) == CART_OK && asked[0] == '\0' && info.count == 11u && info.flags == 0u);
    charged(BYTES);
    assert(list(0u, 100u, 512u, &h, text) == CART_OK && h.flags == CART_LIBRARY_PAGE_END);
    assert(strcmp(text, "live 2/|Live 11/|z/|2b.mp3|10a.mp3|a.mp3|a.wav|B2.MP3|b002.mp3|b10.mp3|歌.mp3|") == 0);

    assert(list(3u, 2u, 512u, &h, text) == CART_OK && h.flags == 0u && strcmp(text, "2b.mp3|10a.mp3|") == 0);
    assert(list(3u, 100u, 8u + 8u + 8u, &h, text) == CART_OK && h.count == 1u && h.flags == 0u);
    assert(list(3u, 1u, 8u + 7u, &h, text) == CART_ERR_OVERFLOW);
    assert(list(3u, 1u, 7u, &h, text) == CART_ERR_OVERFLOW);
    assert(list(99u, 1u, 512u, &h, text) == CART_OK && h.count == 0u && h.flags == CART_LIBRARY_PAGE_END);
    assert(list(0u, 0u, 512u, &h, text) == CART_ERR_INVALID);
}

static void test_limits(void)
{
    char text[256];
    cart_library_head_t h;
    cart_library_info_t info;
    many = 1000u;
    assert(open_dir("a/b", &info) == CART_OK && strcmp(asked, "a/b") == 0);
    assert(info.flags == CART_LIBRARY_TRUNCATED && info.count > BYTES / 13u && info.count < BYTES / 9u);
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
    assert(list(0u, 1u, 512u, &h, text) == CART_OK && h.flags == CART_LIBRARY_PAGE_END);
    scan_err = CART_ERR_IO; /* nothing old remains */
    assert(open_dir("", &info) == CART_ERR_IO && list(0u, 1u, 512u, &h, text) == CART_ERR_NOT_FOUND);
    scan_err = CART_OK;
    static uint8_t zero[CART_LIBRARY_URI_MAX + 1u];
    size_t len = 8u;
    uint8_t resp[8];
    assert(drv_call(CART_LIBRARY_OP_OPEN, zero, 1u, resp, &len) == CART_ERR_INVALID);
    memset(zero, 'a', sizeof(zero));
    len = 8u;
    assert(drv_call(CART_LIBRARY_OP_OPEN, zero, sizeof(zero), resp, &len) == CART_ERR_INVALID);
    len = 8u;
    assert(drv_call(9u, NULL, 0u, resp, &len) == CART_ERR_INVALID);
}

int main(void)
{
    hl_init(&env, &drv_registry, "home", "home");
    hl_create(&env);
    mod_library_t *l;
    mod_library_cfg_t cfg = {.sys = &env.cfg.sys, .dirs = {NULL, scan}, .bytes = 1000u};
    assert(mod_library_create(&cfg, &l) == CART_ERR_INVALID);
    cfg.bytes = BYTES;
    assert(mod_library_create(&cfg, &l) == CART_OK);
    cart_service_t svc = mod_library_service(l);
    svc.memory.max_app_bytes = BYTES;
    hl_register(&env, &svc, NULL);
    drv_begin(&env, CART_LIBRARY_SERVICE);
    hl_start(&env, "home");
    test_order();
    test_limits();
    charged(BYTES);
    drv_launch("b"); /* takes nothing over */
    charged(0u);
    cart_library_info_t info;
    assert(open_dir("", &info) == CART_OK);
    charged(BYTES);
    cart_host_shutdown(env.host);
    mod_library_destroy(l);
    hl_finish(&env);
    return 0;
}
