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
    cart_err_t err = cart_loader_read_manifest(loader, uri, &e->manifest, e->name,
                                               src->scenes ? &src->scenes[src->count] : NULL);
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

typedef struct {
    const char *dir_uri;
    size_t      dir_len;
    char      (*names)[CART_SOURCE_URI_MAX];
    uint32_t    count;
    uint32_t    cap;
} dir_list_t;

static bool has_cart_ext(const char *name, size_t len)
{
    static const char ext[] = ".cart";
    if (len <= sizeof(ext) - 1u) return false;
    const char *tail = name + len - (sizeof(ext) - 1u);
    for (size_t i = 0u; i < sizeof(ext) - 1u; ++i) {
        char c = tail[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
        if (c != ext[i]) return false;
    }
    return true;
}

static bool collect_cart(void *to, const char *name, bool is_dir)
{
    dir_list_t *l = (dir_list_t *)to;
    if (!name || is_dir || name[0] == '.') return true;
    const size_t len = strlen(name);
    if (!has_cart_ext(name, len)) return true;
    const size_t full = l->dir_len != 0u ? l->dir_len + 1u + len : len;
    if (full >= CART_SOURCE_URI_MAX) return true;
    if (l->count == l->cap) return false;
    char *dst = l->names[l->count++];
    if (l->dir_len != 0u) {
        memcpy(dst, l->dir_uri, l->dir_len);
        dst[l->dir_len] = '/';
        memcpy(dst + l->dir_len + 1u, name, len + 1u);
    } else {
        memcpy(dst, name, len + 1u);
    }
    return true;
}

static void sort_names(char (*names)[CART_SOURCE_URI_MAX], uint32_t count)
{
    for (uint32_t i = 1u; i < count; ++i) {
        for (uint32_t j = i; j > 0u && strcmp(names[j - 1u], names[j]) > 0; --j) {
            for (size_t k = 0u; k < CART_SOURCE_URI_MAX; ++k) {
                const char tmp = names[j - 1u][k];
                names[j - 1u][k] = names[j][k];
                names[j][k] = tmp;
            }
        }
    }
}

cart_err_t cart_source_add_dir(cart_source_t *src, cart_loader_t *loader, const cart_dir_api_t *dirs,
                               const char *dir_uri, bool listed)
{
    if (!src || !loader || !dirs || !dirs->scan || !loader->cfg.sys.alloc_fn || !loader->cfg.sys.free_fn) {
        return CART_ERR_INVALID;
    }
    if (!dir_uri) dir_uri = "";
    const size_t dir_len = strlen(dir_uri);
    if (dir_len >= CART_SOURCE_URI_MAX) return CART_ERR_INVALID;
    if (src->count >= src->cap) return CART_ERR_QUOTA;
    const uint32_t room = (uint32_t)(src->cap - src->count);
    char (*names)[CART_SOURCE_URI_MAX] =
        (char (*)[CART_SOURCE_URI_MAX])loader->cfg.sys.alloc_fn(loader->cfg.sys.ctx, (size_t)room * sizeof(*names));
    if (!names) return CART_ERR_NOMEM;
    dir_list_t l = {.dir_uri = dir_uri, .dir_len = dir_len, .names = names, .count = 0u, .cap = room};
    const cart_err_t err = dirs->scan(dirs->ctx, dir_uri, dir_len, collect_cart, &l);
    if (err == CART_OK) {
        sort_names(l.names, l.count);
        for (uint32_t i = 0u; i < l.count && src->count < src->cap; ++i) {
            (void)cart_source_add_file(src, loader, l.names[i], listed);
        }
    }
    loader->cfg.sys.free_fn(loader->cfg.sys.ctx, names);
    return err;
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

static const cart_scene_t *nth_scene(void *ctx, uint32_t index)
{
    const cart_source_t *src = (const cart_source_t *)ctx;
    for (uint32_t i = 0u; src->builtin && i < src->builtin->count; ++i) {
        const cart_scene_list_t *l = src->builtin->apps[i].scenes;
        if (!l) continue;
        if (index < l->count) return &l->scene[index];
        index -= l->count;
    }
    for (uint32_t i = 0u; src->scenes && i < src->count; ++i) {
        if (index < src->scenes[i].count) return &src->scenes[i].scene[index];
        index -= src->scenes[i].count;
    }
    return NULL;
}

cart_scenes_t cart_source_scenes(cart_source_t *src) { return (cart_scenes_t){src, nth_scene}; }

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
