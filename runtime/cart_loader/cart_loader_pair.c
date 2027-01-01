#include "cart_loader.h"

/* Returns CART_LOADER_SLOTS when absent. load_id 0 finds a free slot. */
static uint32_t find_slot(const cart_loader_pair_t *p, uint32_t load_id)
{
    uint32_t i = 0u;
    while (i < CART_LOADER_SLOTS && p->slots[i].load_id != load_id) ++i;
    return i;
}

static const cart_app_loader_t *owner(const cart_loader_pair_t *p, uint32_t load_id)
{
    const uint32_t i = load_id ? find_slot(p, load_id) : CART_LOADER_SLOTS;
    return i < CART_LOADER_SLOTS ? p->slots[i].owner : NULL;
}

static cart_err_t begin_inspect(void *ctx, const char *app_id, uint32_t load_id)
{
    cart_loader_pair_t *p = (cart_loader_pair_t *)ctx;
    if (load_id == 0u || owner(p, load_id)) return CART_ERR_INVALID;
    const uint32_t i = find_slot(p, 0u);
    if (i == CART_LOADER_SLOTS) return CART_ERR_BUSY;
    const cart_app_loader_t *l = &p->first;
    cart_err_t err = l->begin_inspect(l->ctx, app_id, load_id);
    if (err == CART_ERR_NOT_FOUND) {
        l = &p->second;
        err = l->begin_inspect(l->ctx, app_id, load_id);
    }
    if (err != CART_OK) return err;
    p->slots[i].load_id = load_id;
    p->slots[i].owner = l;
    return CART_OK;
}

static cart_load_status_t poll_inspect(void *ctx, uint32_t load_id, cart_manifest_t *out_manifest,
                                       bool *out_is_xip, cart_err_t *out_err)
{
    const cart_app_loader_t *l = owner((const cart_loader_pair_t *)ctx, load_id);
    if (l) return l->poll_inspect(l->ctx, load_id, out_manifest, out_is_xip, out_err);
    *out_err = CART_ERR_NOT_FOUND;
    return CART_LOAD_ERROR;
}

static cart_err_t begin_load_body(void *ctx, uint32_t load_id)
{
    const cart_app_loader_t *l = owner((const cart_loader_pair_t *)ctx, load_id);
    return l ? l->begin_load_body(l->ctx, load_id) : CART_ERR_NOT_FOUND;
}

static cart_load_status_t poll_load_body(void *ctx, uint32_t load_id, const uint8_t **out_buf,
                                         size_t *out_len, cart_err_t *out_err)
{
    const cart_app_loader_t *l = owner((const cart_loader_pair_t *)ctx, load_id);
    if (l) return l->poll_load_body(l->ctx, load_id, out_buf, out_len, out_err);
    *out_err = CART_ERR_NOT_FOUND;
    return CART_LOAD_ERROR;
}

static void release_load(void *ctx, uint32_t load_id, const uint8_t *buf)
{
    cart_loader_pair_t *p = (cart_loader_pair_t *)ctx;
    const cart_app_loader_t *l = owner(p, load_id);
    if (!l) return;
    l->release_load(l->ctx, load_id, buf);
    const uint32_t i = find_slot(p, load_id);
    p->slots[i].load_id = 0u;
    p->slots[i].owner = NULL;
}

void cart_loader_pair_init(cart_loader_pair_t *p, const cart_app_loader_t *first,
                           const cart_app_loader_t *second)
{
    *p = (cart_loader_pair_t){.first = *first, .second = *second};
}

cart_app_loader_t cart_loader_pair_interface(cart_loader_pair_t *p)
{
    return (cart_app_loader_t){
        .ctx = p,
        .begin_inspect = begin_inspect,
        .poll_inspect = poll_inspect,
        .begin_load_body = begin_load_body,
        .poll_load_body = poll_load_body,
        .release_load = release_load
    };
}
