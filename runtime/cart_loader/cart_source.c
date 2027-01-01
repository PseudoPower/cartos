#include "cart_source.h"

#include <string.h>

void cart_source_init(cart_source_t *src, const cart_registry_t *builtin, cart_ext_app_t *ext, uint16_t cap)
{
    *src = (cart_source_t){.builtin = builtin, .ext = ext, .cap = cap};
}

static const cart_ext_app_t *external(const cart_source_t *src, const char *id)
{
    if (!id) return NULL;
    for (uint16_t i = 0; i < src->count; ++i) {
        if (strcmp(src->ext[i].manifest.id, id) == 0) return &src->ext[i];
    }
    return NULL;
}

const cart_manifest_t *cart_source_manifest(const cart_source_t *src, const char *id, const char **name)
{
    const cart_static_app_t *a = cart_registry_find(src->builtin, id);
    if (a) {
        if (name) *name = a->name;
        return a->manifest;
    }
    const cart_ext_app_t *e = external(src, id);
    if (!e) return NULL;
    if (name) *name = e->name;
    return &e->manifest;
}

cart_err_t cart_source_add_file(cart_source_t *src, cart_loader_t *loader, const char *uri, bool listed)
{
    if (!uri || !*uri || strlen(uri) >= CART_SOURCE_URI_MAX) return CART_ERR_INVALID;
    if (src->count >= src->cap) return CART_ERR_QUOTA;
    /* Decode directly into the next unused slot. A failed read has no
     * trustworthy ID and must never shadow a later valid application. */
    cart_ext_app_t *e = &src->ext[src->count];
    cart_err_t err = cart_loader_read_manifest(loader, uri, &e->manifest, e->name);
    if (err != CART_OK) return err;
    if (e->manifest.arch != CART_ARCH_RV32IM) return CART_ERR_INVALID;
    if (cart_source_manifest(src, e->manifest.id, NULL)) return CART_ERR_BUSY;
    memcpy(e->uri, uri, strlen(uri) + 1u);
    e->listed = listed;
    /* A file with a broken icon still runs. */
    const size_t bytes = (size_t)src->icon_side * src->icon_side / 2u;
    e->has_icon = src->icons && cart_loader_read_icon(loader, uri, src->icon_side, src->icons + src->count * bytes) == CART_OK;
    ++src->count;
    return CART_OK;
}

static bool find_icon(void *ctx, const char *id, cart_icon_t *out)
{
    const cart_source_t *src = (const cart_source_t *)ctx;
    const cart_static_app_t *a = cart_registry_find(src->builtin, id);
    if (a) {
        *out = (cart_icon_t){a->icon, CART_ICON_SIDE};
        return a->icon != NULL;
    }
    const cart_ext_app_t *e = external(src, id);
    if (!e || !e->has_icon) return false;
    const size_t bytes = (size_t)src->icon_side * src->icon_side / 2u;
    *out = (cart_icon_t){src->icons + (size_t)(e - src->ext) * bytes, src->icon_side};
    return true;
}

cart_icons_t cart_source_icons(cart_source_t *src) { return (cart_icons_t){src, find_icon}; }

cart_err_t cart_source_find_location(void *ctx, const char *id, cart_location_t *out)
{
    const cart_ext_app_t *e = external((const cart_source_t *)ctx, id);
    if (!e) return CART_ERR_NOT_FOUND;
    *out = (cart_location_t){.uri = e->uri};
    return CART_OK;
}

cart_err_t cart_source_check(const cart_host_t *host, const cart_source_t *src, const char *id,
                             cart_preflight_diag_t *first, cart_preflight_visit_fn visit,
                             void *visit_ctx, uint32_t *grant)
{
    const cart_ext_app_t *e = external(src, id);
    if (!e) return cart_registry_check(host, src->builtin, id, first, visit, visit_ctx, grant);
    return cart_host_check_manifest(host, id, &e->manifest, false, first, visit, visit_ctx, grant);
}
