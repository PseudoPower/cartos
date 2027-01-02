#ifndef CARTOS_SOURCE_H
#define CARTOS_SOURCE_H

#include "cart_dir.h"
#include "cart_icon.h"
#include "cart_loader.h"
#include "cart_registry.h"
#include "cart_scenes.h"

#define CART_SOURCE_URI_MAX 256u

typedef struct {
    cart_manifest_t manifest;
    char name[CART_APP_NAME_MAX];
    char uri[CART_SOURCE_URI_MAX];
    bool listed;
    bool has_icon;
} cart_ext_app_t;

/* Caller-owned storage. Applications are only ever added, on the
 * thread of the host and between its pumps. builtin may be NULL in
 * single-file mode. */
typedef struct {
    const cart_registry_t *builtin;
    cart_ext_app_t *ext;
    uint16_t count, cap;
    uint8_t *icons;     /* set after cart_source_init: cap times icon_side * icon_side / 2 bytes, or NULL */
    uint16_t icon_side; /* CART_ICON_SIDE or half of it */
    cart_ext_scenes_t *scenes; /* likewise: cap of them, or NULL if keys cannot be changed here */
} cart_source_t;

void cart_source_init(cart_source_t *src, const cart_registry_t *builtin, cart_ext_app_t *ext, uint16_t cap);
cart_err_t cart_source_add_file(cart_source_t *src, cart_loader_t *loader, const char *uri, bool listed);
/* Scans dir_uri ("" for the top), sorts matching .cart files, and adds valid
 * applications up to src->cap, skipping broken or duplicate entries. */
cart_err_t cart_source_add_dir(cart_source_t *src, cart_loader_t *loader, const cart_dir_api_t *dirs,
                               const char *dir_uri, bool listed);
/* Lasts as long as the source, which must stay where it is. */
cart_icons_t cart_source_icons(cart_source_t *src);
cart_scenes_t cart_source_scenes(cart_source_t *src);
cart_err_t cart_source_find_location(void *ctx, const char *id, cart_location_t *out);
const cart_manifest_t *cart_source_manifest(const cart_source_t *src, const char *id, const char **name);
cart_err_t cart_source_check(const cart_host_t *host, const cart_source_t *src, const char *id,
                             cart_preflight_diag_t *first, cart_preflight_visit_fn visit,
                             void *visit_ctx, uint32_t *grant);

#endif
