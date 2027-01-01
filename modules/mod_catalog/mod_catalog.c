#include "mod_catalog.h"

#include "cart_catalog_v1.h"

static void count_optional(void *ctx, const cart_preflight_diag_t *diag, bool optional)
{
    (void)diag;
    uint8_t *n = (uint8_t *)ctx;
    if (optional && *n < UINT8_MAX) ++*n;
}

static void describe(const cart_host_t *host, const cart_source_t *src,
                     const char *id, const char *name, const cart_manifest_t *manifest, cart_catalog_item_t *it)
{
    *it = (cart_catalog_item_t){0};
    cart_preflight_diag_t first;
    const cart_err_t err = cart_source_check(host, src, id, &first, count_optional,
                                               &it->optional_issues, &it->grant_bytes);
    memcpy(it->id, id, strlen(id));
    memcpy(it->name, name, strlen(name));
    memcpy(it->detail, first.detail_name, sizeof(it->detail));
    it->expected = first.expected;
    it->actual = first.actual;
    it->io_err = (int32_t)first.io_err;
    it->reason = (uint16_t)first.reason;
    if (err == CART_OK && it->grant_bytes < manifest->resources.host_memory_preferred_bytes) {
        it->flags = CART_CATALOG_ITEM_DEGRADED;
    }
}

static cart_err_t list(const cart_host_t *host, const cart_source_t *src,
                       const cart_catalog_req_t *q, uint8_t *resp, size_t *resp_io_len)
{
    if (*resp_io_len < CART_CATALOG_HEAD_SIZE) return CART_ERR_OVERFLOW;
    cart_wr_t items = cart_wr_init(resp + CART_CATALOG_HEAD_SIZE,
                                   *resp_io_len - CART_CATALOG_HEAD_SIZE);
    cart_catalog_head_t head = {.next_offset = q->offset};
    uint32_t visible = 0u;
    const uint32_t builtins = src->builtin ? src->builtin->count : 0u;
    for (uint32_t i = 0u; i < builtins + src->count; ++i) {
        const cart_static_app_t *a = i < builtins ? &src->builtin->apps[i] : NULL;
        const cart_ext_app_t *e = a ? NULL : &src->ext[i - builtins];
        if (!(a ? a->listed : e->listed)) continue;
        const uint32_t at = visible++;
        if (at != head.next_offset || head.count == q->limit ||
            items.cap - items.len < CART_CATALOG_ITEM_SIZE) {
            continue;
        }
        cart_catalog_item_t it;
        if (a) describe(host, src, a->id, a->name, a->manifest, &it);
        else describe(host, src, e->manifest.id, e->name, &e->manifest, &it);
        cart_catalog_item_encode(&items, &it);
        ++head.count;
        ++head.next_offset;
    }
    if (items.bad) return CART_ERR_FAULT;
    if (head.next_offset >= visible) {
        head.flags = CART_CATALOG_PAGE_END;
    } else if (head.count == 0u) {
        return CART_ERR_OVERFLOW;
    }
    cart_wr_t w = cart_wr_init(resp, CART_CATALOG_HEAD_SIZE);
    cart_catalog_head_encode(&w, &head);
    *resp_io_len = CART_CATALOG_HEAD_SIZE + items.len;
    return CART_OK;
}

static cart_err_t catalog_call(void *ctx, cart_host_t *host, cart_mem_account_t account,
                               uint16_t op, const uint8_t *req, size_t req_len,
                               uint8_t *resp, size_t *resp_io_len)
{
    (void)account;
    const cart_source_t *src = (const cart_source_t *)ctx;
    cart_catalog_req_t q;
    if (!src || op != CART_CATALOG_OP_LIST || !resp ||
        !resp_io_len || !cart_catalog_req_decode(req, req_len, &q)) {
        return CART_ERR_INVALID;
    }
    return list(host, src, &q, resp, resp_io_len);
}

cart_service_t cart_mod_catalog_source_service(const cart_source_t *src)
{
    return (cart_service_t){.name = CART_CATALOG_SERVICE, .version = CART_CATALOG_VERSION,
                            .ctx = (void *)src, .call_sync = catalog_call};
}

static cart_err_t registry_call(void *ctx, cart_host_t *host, cart_mem_account_t account,
                                uint16_t op, const uint8_t *req, size_t req_len,
                                uint8_t *resp, size_t *resp_io_len)
{
    const cart_registry_t *reg = (const cart_registry_t *)ctx;
    if (!reg || (reg->count && !reg->apps)) return CART_ERR_INVALID;
    cart_source_t src = {.builtin = reg};
    return catalog_call(&src, host, account, op, req, req_len, resp, resp_io_len);
}

cart_service_t cart_mod_catalog_service(const cart_registry_t *reg)
{
    union { const cart_registry_t *in; void *out; } ctx = {.in = reg}; /* only read back as const */
    return (cart_service_t){
        .name = CART_CATALOG_SERVICE,
        .version = CART_CATALOG_VERSION,
        .ctx = ctx.out,
        .call_sync = registry_call
    };
}
