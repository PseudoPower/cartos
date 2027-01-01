#include "mod_library.h"

#include <string.h>

struct mod_library {
    cart_sys_hal_t     sys;
    cart_dir_api_t     dirs;
    uint32_t           bytes;
    cart_host_t       *host;
    cart_mem_account_t account;
    cart_mem_ticket_t  ticket;
    /* Entries from the front: kind, len, name, NUL. Their offsets in order from
     * the back, so the first in order is the last in the block. */
    uint8_t           *block;
    uint32_t           used, count;
    bool               opened, truncated;
};

static uint16_t *slot(const mod_library_t *l, uint32_t i)
{
    return (uint16_t *)(void *)l->block + l->bytes / 2u - 1u - i;
}

static uint8_t lower(uint8_t c) { return c >= 'A' && c <= 'Z' ? (uint8_t)(c + ('a' - 'A')) : c; }
static bool digit(uint8_t c) { return c >= '0' && c <= '9'; }

/* "2 b" before "10 a", without regard to case. */
static int compare(const uint8_t *a, const uint8_t *b)
{
    const uint8_t *const a0 = a, *const b0 = b;
    for (;;) {
        if (digit(*a) && digit(*b)) {
            while (*a == '0') ++a;
            while (*b == '0') ++b;
            size_t n = 0u, m = 0u;
            while (digit(a[n])) ++n;
            while (digit(b[m])) ++m;
            const int d = n != m ? (n < m ? -1 : 1) : memcmp(a, b, n);
            if (d != 0) return d;
            a += n;
            b += m;
            continue;
        }
        const uint8_t x = lower(*a), y = lower(*b);
        if (x != y) return x < y ? -1 : 1;
        if (x == 0u) return strcmp((const char *)a0, (const char *)b0);
        ++a;
        ++b;
    }
}

static bool before(const uint8_t *a, const uint8_t *b)
{
    return a[0] != b[0] ? a[0] < b[0] : compare(a + 2, b + 2) < 0;
}

static bool is_music(const char *name, size_t len)
{
    if (len <= 4u) return false;
    char end[5] = {0};
    for (size_t i = 0u; i < 4u; ++i) end[i] = (char)lower((uint8_t)name[len - 4u + i]);
    return strcmp(end, ".mp3") == 0 || strcmp(end, ".wav") == 0;
}

static bool add(void *to, const char *name, bool is_dir)
{
    mod_library_t *l = (mod_library_t *)to;
    const size_t len = strlen(name);
    if (len == 0u || len > CART_LIBRARY_NAME_MAX || name[0] == '.' || (!is_dir && !is_music(name, len)) ||
        !cart_utf8_valid((const uint8_t *)name, len)) {
        return true;
    }
    if (l->used + len + 3u + (l->count + 1u) * 2u > l->bytes) {
        l->truncated = true;
        return false;
    }
    uint8_t *e = l->block + l->used;
    e[0] = (uint8_t)(is_dir ? CART_LIBRARY_DIR : CART_LIBRARY_FILE);
    e[1] = (uint8_t)len;
    memcpy(e + 2, name, len + 1u);
    uint32_t lo = 0u, hi = l->count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (before(e, l->block + *slot(l, mid))) hi = mid;
        else lo = mid + 1u;
    }
    if (l->count > lo) memmove(slot(l, l->count), slot(l, l->count - 1u), (l->count - lo) * 2u);
    *slot(l, lo) = (uint16_t)l->used;
    l->used += (uint32_t)len + 3u;
    ++l->count;
    return true;
}

static void forget(mod_library_t *l)
{
    if (l->block) l->sys.free_fn(l->sys.ctx, l->block);
    if (l->ticket != 0u) (void)cart_mem_release(cart_host_memory(l->host), l->ticket);
    l->block = NULL;
    l->ticket = 0u;
    l->opened = false;
}

static cart_err_t need_block(mod_library_t *l, cart_host_t *host, cart_mem_account_t account)
{
    if (l->block && l->account.app_gen == account.app_gen) return CART_OK;
    forget(l);
    cart_mem_ledger_t *ledger = cart_host_memory(host);
    cart_err_t err = cart_mem_reserve(ledger, account, l->bytes, &l->ticket);
    if (err != CART_OK) {
        l->ticket = 0u;
        return err;
    }
    l->host = host;
    l->account = account;
    err = cart_mem_commit(ledger, l->ticket, l->bytes);
    if (err == CART_OK) {
        l->block = (uint8_t *)l->sys.alloc_fn(l->sys.ctx, l->bytes);
        if (!l->block) err = CART_ERR_NOMEM;
    }
    if (err != CART_OK) forget(l);
    return err;
}

static cart_err_t open_dir(mod_library_t *l, cart_host_t *host, cart_mem_account_t account,
                           const uint8_t *req, size_t req_len, cart_wr_t *w)
{
    if (req_len > CART_LIBRARY_URI_MAX || (req_len != 0u && !cart_utf8_valid(req, req_len))) return CART_ERR_INVALID;
    if (w->cap < CART_LIBRARY_INFO_SIZE) return CART_ERR_OVERFLOW;
    cart_err_t err = need_block(l, host, account);
    if (err != CART_OK) return err;
    l->used = l->count = 0u;
    l->truncated = false;
    err = l->dirs.scan(l->dirs.ctx, req_len != 0u ? (const char *)req : "", req_len, add, l);
    l->opened = err == CART_OK;
    if (err != CART_OK) return err;
    cart_library_info_encode(w, &(cart_library_info_t){
        l->count, l->truncated ? (uint32_t)CART_LIBRARY_TRUNCATED : 0u});
    return CART_OK;
}

static cart_err_t list(const mod_library_t *l, cart_mem_account_t account, const uint8_t *req, size_t req_len,
                       cart_wr_t *w)
{
    uint32_t offset;
    uint16_t limit;
    if (!cart_library_req_decode(req, req_len, &offset, &limit)) return CART_ERR_INVALID;
    if (!l->opened || l->account.app_gen != account.app_gen) return CART_ERR_NOT_FOUND;
    if (w->cap < CART_LIBRARY_HEAD_SIZE) return CART_ERR_OVERFLOW;
    cart_library_head_t h = {.next_offset = offset};
    cart_wr_t items = cart_wr_init(w->buf + CART_LIBRARY_HEAD_SIZE, w->cap - CART_LIBRARY_HEAD_SIZE);
    for (; h.next_offset < l->count && h.count < limit; ++h.next_offset, ++h.count) {
        const uint8_t *e = l->block + *slot(l, h.next_offset);
        if (items.cap - items.len < 2u + (size_t)e[1]) break;
        cart_wr_bytes(&items, e, 2u + (size_t)e[1]);
    }
    if (h.next_offset >= l->count) h.flags = CART_LIBRARY_PAGE_END;
    else if (h.count == 0u) return CART_ERR_OVERFLOW;
    cart_library_head_encode(w, &h);
    w->len += items.len;
    return CART_OK;
}

static cart_err_t library_call(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                               const uint8_t *req, size_t req_len, uint8_t *resp, size_t *resp_io_len)
{
    mod_library_t *l = (mod_library_t *)ctx;
    if (!resp || !resp_io_len) return CART_ERR_INVALID;
    cart_wr_t w = cart_wr_init(resp, *resp_io_len);
    const cart_err_t err = op == CART_LIBRARY_OP_OPEN ? open_dir(l, host, account, req, req_len, &w)
                         : op == CART_LIBRARY_OP_LIST ? list(l, account, req, req_len, &w)
                                                      : CART_ERR_INVALID;
    *resp_io_len = err == CART_OK ? w.len : 0u;
    return err;
}

static void unload(void *ctx, cart_host_t *host, uint32_t gen)
{
    (void)host;
    mod_library_t *l = (mod_library_t *)ctx;
    if (l->block && l->account.app_gen == gen) forget(l);
}

cart_err_t mod_library_create(const mod_library_cfg_t *cfg, mod_library_t **out)
{
    if (!cfg || !out || !cfg->sys || !cfg->sys->alloc_fn || !cfg->sys->free_fn || !cfg->dirs.scan ||
        cfg->bytes > MOD_LIBRARY_BYTES || (cfg->bytes != 0u && cfg->bytes < 1024u)) {
        return CART_ERR_INVALID;
    }
    *out = (mod_library_t *)cfg->sys->alloc_fn(cfg->sys->ctx, sizeof(mod_library_t));
    if (!*out) return CART_ERR_NOMEM;
    **out = (mod_library_t){
        .sys = *cfg->sys, .dirs = cfg->dirs, .bytes = (cfg->bytes != 0u ? cfg->bytes : MOD_LIBRARY_BYTES) & ~1u
    };
    return CART_OK;
}

void mod_library_destroy(mod_library_t *l)
{
    if (l) l->sys.free_fn(l->sys.ctx, l);
}

cart_service_t mod_library_service(mod_library_t *l)
{
    return (cart_service_t){.name = CART_LIBRARY_SERVICE, .version = CART_LIBRARY_VERSION, .ctx = l,
                            .call_sync = library_call, .on_app_unload = unload};
}
