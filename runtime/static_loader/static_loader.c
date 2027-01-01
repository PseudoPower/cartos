#include "static_loader.h"

/* Returns CART_STATIC_LOADER_SLOTS when absent. load_id 0 finds a free slot. */
static uint32_t find_slot(const cart_static_loader_t *l, uint32_t load_id)
{
    uint32_t i = 0u;
    while (i < CART_STATIC_LOADER_SLOTS && l->slots[i].load_id != load_id) ++i;
    return i;
}

static cart_err_t begin_inspect(void *ctx, const char *app_id, uint32_t load_id)
{
    cart_static_loader_t *l = (cart_static_loader_t *)ctx;
    if (load_id == 0u || find_slot(l, load_id) < CART_STATIC_LOADER_SLOTS) {
        return CART_ERR_INVALID;
    }
    const cart_static_app_t *app = cart_registry_find(l->reg, app_id);
    if (!app) return CART_ERR_NOT_FOUND;
    const uint32_t i = find_slot(l, 0u);
    if (i == CART_STATIC_LOADER_SLOTS) return CART_ERR_BUSY;
    l->slots[i].load_id = load_id;
    l->slots[i].app = app;
    l->slots[i].body = false;
    return CART_OK;
}

static cart_load_status_t poll_inspect(void *ctx, uint32_t load_id, cart_manifest_t *out_manifest,
                                       bool *out_is_xip, cart_err_t *out_err)
{
    const cart_static_loader_t *l = (const cart_static_loader_t *)ctx;
    const uint32_t i = find_slot(l, load_id);
    if (load_id == 0u || i == CART_STATIC_LOADER_SLOTS) {
        *out_err = CART_ERR_NOT_FOUND;
        return CART_LOAD_ERROR;
    }
    *out_manifest = *l->slots[i].app->manifest;
    *out_is_xip = true;
    *out_err = CART_OK;
    return CART_LOAD_READY;
}

static cart_err_t begin_load_body(void *ctx, uint32_t load_id)
{
    cart_static_loader_t *l = (cart_static_loader_t *)ctx;
    const uint32_t i = find_slot(l, load_id);
    if (load_id == 0u || i == CART_STATIC_LOADER_SLOTS) return CART_ERR_NOT_FOUND;
    if (l->slots[i].body) return CART_ERR_INVALID;
    l->slots[i].body = true;
    return CART_OK;
}

static cart_load_status_t poll_load_body(void *ctx, uint32_t load_id, const uint8_t **out_buf,
                                         size_t *out_len, cart_err_t *out_err)
{
    const cart_static_loader_t *l = (const cart_static_loader_t *)ctx;
    const uint32_t i = find_slot(l, load_id);
    if (load_id == 0u || i == CART_STATIC_LOADER_SLOTS || !l->slots[i].body) {
        *out_err = CART_ERR_NOT_FOUND;
        return CART_LOAD_ERROR;
    }
    *out_buf = (const uint8_t *)(const void *)l->slots[i].app->entry;
    *out_len = sizeof(*l->slots[i].app->entry);
    *out_err = CART_OK;
    return CART_LOAD_READY;
}

static void release_load(void *ctx, uint32_t load_id, const uint8_t *buf)
{
    (void)buf; /* borrowed from the registry, nothing to free */
    cart_static_loader_t *l = (cart_static_loader_t *)ctx;
    const uint32_t i = find_slot(l, load_id);
    if (load_id == 0u || i == CART_STATIC_LOADER_SLOTS) return;
    l->slots[i].load_id = 0u;
    l->slots[i].app = NULL;
    l->slots[i].body = false;
}

void cart_static_loader_init(cart_static_loader_t *l, const cart_registry_t *reg)
{
    *l = (cart_static_loader_t){.reg = reg};
}

cart_app_loader_t cart_static_loader_interface(cart_static_loader_t *l)
{
    return (cart_app_loader_t){
        .ctx = l,
        .begin_inspect = begin_inspect,
        .poll_inspect = poll_inspect,
        .begin_load_body = begin_load_body,
        .poll_load_body = poll_load_body,
        .release_load = release_load
    };
}

uint32_t cart_static_loader_live(const cart_static_loader_t *l)
{
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < CART_STATIC_LOADER_SLOTS; ++i) n += l->slots[i].load_id != 0u;
    return n;
}
