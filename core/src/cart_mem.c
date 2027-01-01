#include "cart_mem_internal.h"
#include <string.h>

static uint32_t smaller(uint32_t a, uint32_t b) { return a < b ? a : b; }

static cart_err_t plan(const cart_mem_profile_t *profile, const cart_resource_req_t *req,
                       uint32_t *grant)
{
    const uint32_t pref = req->host_memory_preferred_bytes;
    const uint32_t min = req->host_memory_min_bytes;
    const uint32_t cap = smaller(profile->app_pool_bytes, profile->max_app_host_bytes);
    *grant = 0;
    if (pref && pref < min) return CART_ERR_INVALID;
    if (cap < min) return CART_ERR_QUOTA;
    *grant = pref ? smaller(pref, cap) : cap;
    return CART_OK;
}

cart_err_t cart_mem_plan(const cart_mem_profile_t *profile, const cart_manifest_t *manifest,
                         cart_preflight_diag_t *diag, uint32_t *grant)
{
    const cart_err_t err = plan(profile, &manifest->resources, grant);
    *diag = (cart_preflight_diag_t){0};
    const char *end = memchr(manifest->id, 0, sizeof(manifest->id));
    if (!end || end == manifest->id) {
        *grant = 0;
        diag->reason = CART_PF_MANIFEST_INVALID;
        return CART_ERR_INVALID;
    }
    memcpy(diag->app_id, manifest->id, (size_t)(end - manifest->id));
    if (err == CART_ERR_INVALID) {
        diag->reason = CART_PF_MANIFEST_INVALID;
    } else if (err == CART_ERR_QUOTA) {
        diag->reason = CART_PF_HOST_MEMORY_EXCEEDED;
        diag->expected = manifest->resources.host_memory_min_bytes;
        diag->actual = smaller(profile->app_pool_bytes, profile->max_app_host_bytes);
    }
    return err;
}

static uint32_t occupied(const cart_mem_usage_t *u)
{
    return u->reserved_bytes + u->committed_bytes;
}

cart_err_t cart_mem_activate_locked(cart_mem_ledger_t *ledger, uint32_t gen,
                                    const cart_resource_req_t *req)
{
    cart_mem_stats_t *s = &ledger->stats;
    if (ledger->stopping || gen <= ledger->last_gen) return CART_ERR_STALE;
    if (s->app_gen) return CART_ERR_BUSY;
    const cart_mem_profile_t *profile = &ledger->cfg->memory;
    uint32_t grant;
    const cart_err_t err = plan(profile, req, &grant);
    if (err != CART_OK) return err;

    /* All remaining APP charges are retiring generations. */
    grant = smaller(grant, profile->app_pool_bytes - occupied(&s->app_pool));
    if (grant < req->host_memory_min_bytes) return CART_ERR_BUSY;
    ledger->last_gen = gen;
    s->app_gen = gen;
    s->grant_bytes = grant;
    return CART_OK;
}

void cart_mem_retire_locked(cart_mem_ledger_t *ledger, bool shutdown)
{
    if (shutdown) ledger->stopping = true;
    ledger->stats.app_gen = 0;
    ledger->stats.grant_bytes = 0;
    ledger->stats.active = (cart_mem_usage_t){0};
    /* Outstanding tickets keep their original gen and full pool charge. */
}

static cart_mem_usage_t *usage(cart_mem_stats_t *s, cart_mem_pool_t pool)
{
    if (pool == CART_MEM_APP) return &s->app_pool;
    if (pool == CART_MEM_SYSTEM) return &s->system;
    return &s->background;
}

static void reserve_bytes(cart_mem_usage_t *u, uint32_t bytes)
{
    u->reserved_bytes += bytes;
    if (u->peak_bytes < occupied(u)) u->peak_bytes = occupied(u);
}

static cart_err_t reserve_locked(cart_mem_ledger_t *l, cart_mem_account_t a, uint32_t bytes,
                                 cart_mem_ticket_t *out)
{
    if (l->stopping) return CART_ERR_STALE;
    if (!a.svc_id || a.svc_id > CART_SERVICE_CAP || !l->services[a.svc_id - 1u])
        return CART_ERR_INVALID;

    const cart_mem_policy_t *policy = &l->services[a.svc_id - 1u]->memory;
    const cart_mem_profile_t *profile = &l->cfg->memory;
    cart_mem_stats_t *s = &l->stats;
    uint32_t cap;
    switch (a.pool) {
    case CART_MEM_APP:
        if (!a.app_gen || a.app_gen != s->app_gen) return CART_ERR_STALE;
        if (bytes > s->grant_bytes - occupied(&s->active)) return CART_ERR_QUOTA;
        cap = profile->app_pool_bytes;
        break;
    case CART_MEM_SYSTEM:
        if (a.app_gen || !policy->allow_system) return CART_ERR_DENIED;
        cap = profile->system_pool_bytes;
        break;
    case CART_MEM_BACKGROUND:
        if (a.app_gen || !policy->allow_background) return CART_ERR_DENIED;
        cap = profile->background_pool_bytes;
        break;
    default:
        return CART_ERR_INVALID;
    }

    cart_mem_usage_t *pool = usage(s, a.pool);
    if (bytes > cap - occupied(pool)) return CART_ERR_QUOTA;
    cart_mem_entry_t *free_slot = NULL;
    uint32_t service_bytes = 0;
    for (size_t i = 0; i < CART_MEM_TICKETS; ++i) {
        cart_mem_entry_t *e = &l->entries[i];
        if (!e->ticket) {
            if (!free_slot) free_slot = e;
        } else if (a.pool == CART_MEM_APP && e->app_gen == a.app_gen && e->svc_id == a.svc_id) {
            service_bytes += e->bytes;
        }
    }
    if (a.pool == CART_MEM_APP && bytes > policy->max_app_bytes - service_bytes)
        return CART_ERR_QUOTA;
    if (!free_slot) return CART_ERR_BUSY;
    if (l->last_ticket == UINT64_MAX) return CART_ERR_OVERFLOW;

    *free_slot = (cart_mem_entry_t){
        .ticket = ++l->last_ticket, .app_gen = a.app_gen, .svc_id = a.svc_id,
        .pool = (uint8_t)a.pool, .bytes = bytes
    };
    reserve_bytes(pool, bytes);
    if (a.pool == CART_MEM_APP) reserve_bytes(&s->active, bytes);
    *out = free_slot->ticket;
    return CART_OK;
}

cart_err_t cart_mem_reserve(cart_mem_ledger_t *l, cart_mem_account_t account,
                            size_t bytes, cart_mem_ticket_t *out_ticket)
{
    if (!l || !out_ticket || !bytes) return CART_ERR_INVALID;
    if (bytes > UINT32_MAX) return CART_ERR_OVERFLOW;
    const cart_sys_hal_t *sys = &l->cfg->sys;
    sys->lock_fn(sys->ctx);
    const cart_err_t err = reserve_locked(l, account, (uint32_t)bytes, out_ticket);
    sys->unlock_fn(sys->ctx);
    return err;
}

static void settle(cart_mem_usage_t *u, const cart_mem_entry_t *e, uint32_t actual)
{
    if (e->committed) u->committed_bytes -= e->bytes;
    else u->reserved_bytes -= e->bytes;
    u->committed_bytes += actual;
}

/* A zero actual is used internally only for release/rollback. */
static cart_err_t finish(cart_mem_ledger_t *l, cart_mem_ticket_t ticket, uint32_t actual)
{
    if (!l || !ticket) return CART_ERR_INVALID;
    const cart_sys_hal_t *sys = &l->cfg->sys;
    cart_err_t err = CART_ERR_STALE;
    sys->lock_fn(sys->ctx);
    for (size_t i = 0; i < CART_MEM_TICKETS; ++i) {
        cart_mem_entry_t *e = &l->entries[i];
        if (e->ticket != ticket) continue;
        if (actual && e->committed) break;
        if (actual > e->bytes) {
            err = CART_ERR_OVERFLOW;
            break;
        }
        settle(usage(&l->stats, (cart_mem_pool_t)e->pool), e, actual);
        if (e->app_gen && e->app_gen == l->stats.app_gen)
            settle(&l->stats.active, e, actual);
        if (actual) {
            e->bytes = actual;
            e->committed = true;
        } else {
            *e = (cart_mem_entry_t){0};
        }
        err = CART_OK;
        break;
    }
    sys->unlock_fn(sys->ctx);
    return err;
}

cart_err_t cart_mem_commit(cart_mem_ledger_t *l, cart_mem_ticket_t ticket, size_t actual)
{
    if (!actual) return CART_ERR_INVALID;
    if (actual > UINT32_MAX) return CART_ERR_OVERFLOW;
    return finish(l, ticket, (uint32_t)actual);
}

cart_err_t cart_mem_release(cart_mem_ledger_t *l, cart_mem_ticket_t ticket)
{
    return finish(l, ticket, 0);
}

cart_err_t cart_mem_snapshot(cart_mem_ledger_t *l, cart_mem_stats_t *out)
{
    if (!l || !out) return CART_ERR_INVALID;
    const cart_sys_hal_t *sys = &l->cfg->sys;
    sys->lock_fn(sys->ctx);
    *out = l->stats;
    sys->unlock_fn(sys->ctx);
    return CART_OK;
}
