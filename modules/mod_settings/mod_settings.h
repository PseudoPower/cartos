#ifndef CARTOS_MOD_SETTINGS_H
#define CARTOS_MOD_SETTINGS_H

/* settings v1. Holds the values; the host puts them into effect and keeps them.
 * Main thread only. */
#include "cart_host.h"
#include "cart_settings_v1.h"

#define MOD_SETTINGS_SAVE_MS 2000u /* after the last change, to spare the flash */

typedef struct mod_settings mod_settings_t;

typedef struct {
    const cart_sys_hal_t *sys; /* copied */
    uint32_t offered;          /* bit 1 << id for each the device has */
    void    *ctx;
    /* False if nothing was kept. NULL: nothing is, and nothing is saved. */
    bool   (*load)(void *ctx, uint32_t id, uint32_t *out);
    void   (*save)(void *ctx, uint32_t id, uint32_t value);
    void   (*apply)(void *ctx, uint32_t id, uint32_t value); /* at every change, and once in create */
} mod_settings_cfg_t;

cart_err_t     mod_settings_create(const mod_settings_cfg_t *cfg, mod_settings_t **out);
void           mod_settings_destroy(mod_settings_t *s); /* saves what is left */
cart_service_t mod_settings_service(mod_settings_t *s);

uint32_t mod_settings_get(const mod_settings_t *s, uint32_t id); /* 0 if not offered */
/* For keys of the host: changes, applies and tells the application in front. */
uint32_t mod_settings_step(mod_settings_t *s, cart_host_t *host, uint32_t id, int way);
/* It was changed by other means and is in effect already. */
void     mod_settings_note(mod_settings_t *s, cart_host_t *host, uint32_t id, uint32_t value);
/* Saves when it is time. Returns milliseconds until then, UINT32_MAX for never. */
uint32_t mod_settings_tick(mod_settings_t *s);

#endif /* CARTOS_MOD_SETTINGS_H */
