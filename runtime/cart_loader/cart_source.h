#ifndef CARTOS_SOURCE_H
#define CARTOS_SOURCE_H

#include "cart_loader.h"
#include "cart_registry.h"

#define CART_SOURCE_URI_MAX 256u

typedef struct {
    cart_manifest_t manifest;
    char name[CART_APP_NAME_MAX];
    char uri[CART_SOURCE_URI_MAX];
    bool listed;
} cart_ext_app_t;

/* Caller-owned storage. Populate at startup, then keep immutable while
 * serving the catalog and loader. builtin may be NULL in single-file mode. */
typedef struct {
    const cart_registry_t *builtin;
    cart_ext_app_t *ext;
    uint16_t count, cap;
} cart_source_t;

void cart_source_init(cart_source_t *src, const cart_registry_t *builtin, cart_ext_app_t *ext, uint16_t cap);
cart_err_t cart_source_add_file(cart_source_t *src, cart_loader_t *loader, const char *uri, bool listed);
cart_err_t cart_source_find_location(void *ctx, const char *id, cart_location_t *out);
const cart_manifest_t *cart_source_manifest(const cart_source_t *src, const char *id, const char **name);
cart_err_t cart_source_check(const cart_host_t *host, const cart_source_t *src, const char *id,
                             cart_preflight_diag_t *first, cart_preflight_visit_fn visit,
                             void *visit_ctx, uint32_t *grant);

#endif
