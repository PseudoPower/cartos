#ifndef CARTOS_REGISTRY_H
#define CARTOS_REGISTRY_H

#include "cart_guest.h"
#include "cart_host.h"
#include "cart_scene.h"

/* Built-in native applications, shared read-only by the loader and the catalog.
 * Keep the table and everything it points to unchanged while a host uses it. */
typedef struct {
    const char                    *id;       /* registration ID, checked against the manifest */
    const char                    *name;     /* UTF-8 display name */
    const cart_manifest_t         *manifest;
    const cart_app_entry_t *entry;
    bool                           listed;   /* visible through catalog.v1 */
    const uint8_t                 *icon;     /* CART_ICON_BYTES as in cart_icon.h, NULL = none */
    const cart_scene_list_t       *scenes;   /* from the manifest, NULL = none */
} cart_static_app_t;

typedef struct {
    const cart_static_app_t *apps;
    uint16_t                 count;
} cart_registry_t;

const cart_static_app_t *cart_registry_find(const cart_registry_t *reg, const char *id);

/* Run once before creating the host. Rejects what makes the table unusable:
 * missing or oversized fields, duplicate IDs, a manifest that is not native
 * (the entry would reach the wrong runner), state larger than the declared
 * RAM, and unknown home / fallback IDs (NULL skips that check). An incompatible
 * manifest is NOT rejected: preflight reports it, so a Launcher can show why.
 * out_bad (optional) receives the offending record, NULL when not tied to one. */
cart_err_t cart_registry_validate(const cart_registry_t *reg, const char *home_id,
                                  const char *fallback_id, const cart_static_app_t **out_bad);

/* Same rules as an actual launch, without touching the host's launch diagnostic.
 * An unknown ID reports CART_PF_LOAD_ERROR / CART_ERR_NOT_FOUND. Call it for the
 * fallback app after registering services: recovery must not depend on luck. */
cart_err_t cart_registry_check(const cart_host_t *host, const cart_registry_t *reg,
                               const char *id, cart_preflight_diag_t *out_first,
                               cart_preflight_visit_fn visit, void *visit_ctx,
                               uint32_t *out_grant_bytes);

#endif /* CARTOS_REGISTRY_H */
