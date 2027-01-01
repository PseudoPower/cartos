#ifndef CARTOS_MEM_INTERNAL_H
#define CARTOS_MEM_INTERNAL_H

#include "cart_host.h"

/* Bound both storage and lock hold time. Charge small objects by arena. */
#define CART_MEM_TICKETS 64u
#define CART_SERVICE_CAP 32u

typedef struct {
    cart_mem_ticket_t ticket;
    uint32_t app_gen;
    uint32_t bytes;
    uint16_t svc_id;
    uint8_t pool;
    bool committed;
} cart_mem_entry_t;

struct cart_mem_ledger {
    cart_mem_entry_t entries[CART_MEM_TICKETS];
    cart_mem_stats_t stats;
    cart_mem_ticket_t last_ticket;
    const cart_host_cfg_t *cfg; /* immutable host-owned copy */
    const cart_service_t *const *services; /* frozen registry, slot = id - 1 */
    uint32_t last_gen;
    bool stopping;
};

/* Zero-initialize the ledger in place, set cfg and services before use.
 * The caller validates the manifest ID and structural bounds first. */
cart_err_t cart_mem_plan(const cart_mem_profile_t *profile, const cart_manifest_t *manifest,
                         cart_preflight_diag_t *diag, uint32_t *grant);

/* Called with the host lock held during app_gen publication/retirement. */
cart_err_t cart_mem_activate_locked(cart_mem_ledger_t *ledger, uint32_t gen,
                                    const cart_resource_req_t *req);
void cart_mem_retire_locked(cart_mem_ledger_t *ledger, bool shutdown);

#endif
