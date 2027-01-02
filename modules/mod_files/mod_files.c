#include "mod_files.h"

#include "cart_file_name.h"

#include <string.h>

struct mod_files {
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
    const char        *types; /* during OPEN */
    size_t             types_len;
    bool               top; /* the directory is */
    bool               pending;
    uint32_t           req_id;
    uint16_t           req_len;
    uint8_t            req[CART_FILES_OPEN_MAX];
};

static uint16_t *slot(const mod_files_t *l, uint32_t i)
{
    return (uint16_t *)(void *)l->block + l->bytes / 2u - 1u - i;
}

static bool before(const uint8_t *a, const uint8_t *b)
{
    return a[0] != b[0] ? a[0] < b[0] : cart_name_compare(a + 2, b + 2) < 0;
}

static bool add(void *to, const char *name, bool is_dir)
{
    mod_files_t *l = (mod_files_t *)to;
    const size_t len = strlen(name);
    if (!cart_name_ok(name, len) || (!is_dir && !cart_name_is(name, len, l->types, l->types_len))) return true;
    if (is_dir && l->top && l->types_len != 0u && strcmp(name, CART_FILES_OWN) == 0) return true;
    if (l->used + len + 3u + (l->count + 1u) * 2u > l->bytes) {
        l->truncated = true;
        return false;
    }
    uint8_t *e = l->block + l->used;
    e[0] = (uint8_t)(is_dir ? CART_FILES_DIR : CART_FILES_FILE);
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

static void forget(mod_files_t *l)
{
    if (l->block) l->sys.free_fn(l->sys.ctx, l->block);
    if (l->ticket != 0u) (void)cart_mem_release(cart_host_memory(l->host), l->ticket);
    l->block = NULL;
    l->ticket = 0u;
    l->opened = false;
}

static cart_err_t need_block(mod_files_t *l, cart_host_t *host, cart_mem_account_t account)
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

static cart_err_t files_start(void *ctx, cart_host_t *host, cart_mem_account_t account, uint32_t req_id,
                              uint16_t op, const uint8_t *req, size_t req_len)
{
    mod_files_t *l = (mod_files_t *)ctx;
    if (op != CART_FILES_OP_OPEN) return CART_ERR_INVALID;
    const char *types = NULL, *dir = NULL;
    size_t types_len = 0u, dir_len = 0u;
    if (!cart_files_open_decode(req, req_len, &types, &types_len, &dir, &dir_len)) {
        return CART_ERR_INVALID;
    }
    const cart_err_t err = need_block(l, host, account);
    if (err != CART_OK) return err;
    if (l->pending) (void)cart_complete_async(host, account.app_gen, l->req_id, CART_ERR_STALE, NULL, 0u, NULL);
    l->opened = false;
    memcpy(l->req, req, req_len);
    l->req_len = (uint16_t)req_len;
    l->req_id = req_id;
    l->pending = true;
    return CART_OK;
}

bool mod_files_tick(mod_files_t *l)
{
    if (!l || !l->pending) return false;
    l->pending = false;
    const char *types = NULL, *dir = NULL;
    size_t types_len = 0u, dir_len = 0u;
    cart_err_t err = cart_files_open_decode(l->req, l->req_len, &types, &types_len, &dir, &dir_len)
                         ? CART_OK : CART_ERR_INVALID;
    uint8_t payload[CART_FILES_INFO_SIZE];
    size_t payload_len = 0u;
    if (err == CART_OK) {
        l->used = l->count = 0u;
        l->truncated = false;
        l->types = types;
        l->types_len = types_len;
        l->top = dir_len == 0u;
        err = l->dirs.scan(l->dirs.ctx, dir_len != 0u ? dir : "", dir_len, add, l);
        l->types = NULL;
        l->opened = err == CART_OK;
        if (err == CART_OK) {
            cart_wr_t w = cart_wr_init(payload, sizeof(payload));
            cart_files_info_encode(&w, &(cart_files_info_t){
                l->count, l->truncated ? (uint32_t)CART_FILES_TRUNCATED : 0u});
            payload_len = w.len;
        }
    }
    (void)cart_complete_async(l->host, l->account.app_gen, l->req_id, err, payload, payload_len, NULL);
    return true;
}

static cart_err_t list(const mod_files_t *l, cart_mem_account_t account, const uint8_t *req, size_t req_len,
                       cart_wr_t *w)
{
    uint32_t offset;
    uint16_t limit;
    if (!cart_files_req_decode(req, req_len, &offset, &limit)) return CART_ERR_INVALID;
    if (!l->opened || l->account.app_gen != account.app_gen) return CART_ERR_NOT_FOUND;
    if (w->cap < CART_FILES_HEAD_SIZE) return CART_ERR_OVERFLOW;
    cart_files_head_t h = {.next_offset = offset};
    cart_wr_t items = cart_wr_init(w->buf + CART_FILES_HEAD_SIZE, w->cap - CART_FILES_HEAD_SIZE);
    for (; h.next_offset < l->count && h.count < limit; ++h.next_offset, ++h.count) {
        const uint8_t *e = l->block + *slot(l, h.next_offset);
        if (items.cap - items.len < 2u + (size_t)e[1]) break;
        cart_wr_bytes(&items, e, 2u + (size_t)e[1]);
    }
    if (h.next_offset >= l->count) h.flags = CART_FILES_PAGE_END;
    else if (h.count == 0u) return CART_ERR_OVERFLOW;
    cart_files_head_encode(w, &h);
    w->len += items.len;
    return CART_OK;
}

static cart_err_t find(const mod_files_t *l, cart_mem_account_t account, const uint8_t *req, size_t req_len,
                       cart_wr_t *w)
{
    if (req_len == 0u || req_len > CART_FILES_NAME_MAX) return CART_ERR_INVALID;
    if (w->cap < 4u) return CART_ERR_OVERFLOW;
    if (!l->opened || l->account.app_gen != account.app_gen) return CART_ERR_NOT_FOUND;
    for (uint32_t i = 0u; i < l->count; ++i) {
        const uint8_t *e = l->block + *slot(l, i);
        if (e[1] != req_len || memcmp(e + 2, req, req_len) != 0) continue;
        cart_wr_u32(w, i);
        return CART_OK;
    }
    return CART_ERR_NOT_FOUND;
}

static cart_err_t files_call(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                               const uint8_t *req, size_t req_len, uint8_t *resp, size_t *resp_io_len)
{
    (void)host;
    mod_files_t *l = (mod_files_t *)ctx;
    if (!resp || !resp_io_len) return CART_ERR_INVALID;
    cart_wr_t w = cart_wr_init(resp, *resp_io_len);
    const cart_err_t err = op == CART_FILES_OP_LIST ? list(l, account, req, req_len, &w)
                         : op == CART_FILES_OP_FIND ? find(l, account, req, req_len, &w)
                                                      : CART_ERR_INVALID;
    *resp_io_len = err == CART_OK ? w.len : 0u;
    return err;
}

static void unload(void *ctx, cart_host_t *host, uint32_t gen)
{
    (void)host;
    mod_files_t *l = (mod_files_t *)ctx;
    if (l->account.app_gen != gen) return;
    l->pending = false;
    l->req_id = 0u;
    if (l->block) forget(l);
}

cart_err_t mod_files_create(const mod_files_cfg_t *cfg, mod_files_t **out)
{
    if (!cfg || !out || !cfg->sys || !cfg->sys->alloc_fn || !cfg->sys->free_fn || !cfg->dirs.scan ||
        cfg->bytes > MOD_FILES_BYTES || (cfg->bytes != 0u && cfg->bytes < 1024u)) {
        return CART_ERR_INVALID;
    }
    mod_files_t *l = (mod_files_t *)cfg->sys->alloc_fn(cfg->sys->ctx, sizeof(*l));
    if (!l) return CART_ERR_NOMEM;
    memset(l, 0, sizeof(*l));
    l->sys = *cfg->sys;
    l->dirs = cfg->dirs;
    l->bytes = (cfg->bytes != 0u ? cfg->bytes : MOD_FILES_BYTES) & ~1u;
    *out = l;
    return CART_OK;
}

void mod_files_destroy(mod_files_t *l)
{
    if (l) l->sys.free_fn(l->sys.ctx, l);
}

cart_service_t mod_files_service(mod_files_t *l)
{
    return (cart_service_t){.name = CART_FILES_SERVICE, .version = CART_FILES_VERSION, .ctx = l,
                            .call_sync = files_call, .call_async = files_start, .on_app_unload = unload};
}
