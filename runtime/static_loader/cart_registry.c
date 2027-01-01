#include "cart_registry.h"
#include "cart_abi_wire.h"

#include <string.h>

static bool text_fits(const char *s, size_t field)
{
    const char *end = s ? (const char *)memchr(s, 0, field) : NULL;
    return end && end != s && cart_utf8_valid((const uint8_t *)s, (size_t)(end - s));
}

const cart_static_app_t *cart_registry_find(const cart_registry_t *reg, const char *id)
{
    if (!reg || !id) return NULL;
    for (uint16_t i = 0u; i < reg->count; ++i) {
        if (strcmp(reg->apps[i].id, id) == 0) return &reg->apps[i];
    }
    return NULL;
}

cart_err_t cart_registry_validate(const cart_registry_t *reg, const char *home_id,
                                  const char *fallback_id, const cart_static_app_t **out_bad)
{
    if (out_bad) *out_bad = NULL;
    if (!reg || !reg->apps || reg->count == 0u) return CART_ERR_INVALID;

    for (uint16_t i = 0u; i < reg->count; ++i) {
        const cart_static_app_t *a = &reg->apps[i];
        bool ok = text_fits(a->id, CART_APP_ID_MAX) && text_fits(a->name, CART_APP_NAME_MAX) &&
                  a->manifest && a->entry && a->entry->on_event &&
                  a->manifest->arch == CART_ARCH_NATIVE &&
                  a->entry->state_bytes <= a->manifest->ram_bytes;
        for (uint16_t j = 0u; ok && j < i; ++j) ok = strcmp(reg->apps[j].id, a->id) != 0;
        if (!ok) {
            if (out_bad) *out_bad = a;
            return CART_ERR_INVALID;
        }
    }
    if (home_id && !cart_registry_find(reg, home_id)) return CART_ERR_NOT_FOUND;
    if (fallback_id && !cart_registry_find(reg, fallback_id)) return CART_ERR_NOT_FOUND;
    return CART_OK;
}

cart_err_t cart_registry_check(const cart_host_t *host, const cart_registry_t *reg,
                               const char *id, cart_preflight_diag_t *out_first,
                               cart_preflight_visit_fn visit, void *visit_ctx,
                               uint32_t *out_grant_bytes)
{
    const cart_static_app_t *app = cart_registry_find(reg, id);
    if (app) {
        return cart_host_check_manifest(host, id, app->manifest, true, out_first, visit,
                                        visit_ctx, out_grant_bytes);
    }

    cart_preflight_diag_t diag = {.reason = CART_PF_LOAD_ERROR, .io_err = CART_ERR_NOT_FOUND};
    if (text_fits(id, CART_APP_ID_MAX)) memcpy(diag.app_id, id, strlen(id));
    if (out_grant_bytes) *out_grant_bytes = 0u;
    if (out_first) *out_first = diag;
    if (visit) visit(visit_ctx, &diag, false);
    return CART_ERR_NOT_FOUND;
}
