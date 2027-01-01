#include "cart_internal.h"

void cart_handle_init_table(cart_host_t *host)
{
    for (uint32_t i = 0; i < host->handle_cap; ++i) {
        cart_handle_entry_t *e = &host->handles[i];
        *e = (cart_handle_entry_t){0};
        e->gen = 1u;
        e->next_free = (i + 1u < host->handle_cap)
                           ? (uint16_t)(i + 1u)
                           : CART_HANDLE_FREE_NONE;
    }
    host->handle_free_head = (host->handle_cap > 0u) ? 0u : CART_HANDLE_FREE_NONE;
    host->handle_used = 0u;
    host->handle_peak = 0u;
}

static uint16_t next_gen(uint16_t gen)
{
    uint16_t next = (uint16_t)(gen + 1u);
    return next ? next : 1u;
}

cart_handle_t cart_handle_create(cart_host_t *host,
                                 uint16_t type_id,
                                 cart_scope_t scope,
                                 void *ptr,
                                 cart_handle_dtor_fn dtor,
                                 void *dtor_ctx)
{
    if (!host || !ptr || type_id == CART_TYPE_NONE) return CART_HANDLE_INVALID;
    if (scope != CART_SCOPE_APP && scope != CART_SCOPE_SYSTEM) return CART_HANDLE_INVALID;
    if (host->shutting_down) return CART_HANDLE_INVALID;
    if (host->handle_free_head == CART_HANDLE_FREE_NONE) return CART_HANDLE_INVALID;

    const uint16_t idx = host->handle_free_head;
    cart_handle_entry_t *e = &host->handles[idx];
    host->handle_free_head = e->next_free;

    e->ptr = ptr;
    e->dtor = dtor;
    e->dtor_ctx = dtor_ctx;
    e->type_id = type_id;
    e->scope = (uint8_t)scope;
    e->used = 1u;
    e->next_free = CART_HANDLE_FREE_NONE;

    ++host->handle_used;
    if (host->handle_used > host->handle_peak) host->handle_peak = host->handle_used;

    return ((uint32_t)e->gen << 16u) | (uint32_t)idx;
}

void *cart_handle_get(cart_host_t *host,
                      cart_handle_t h,
                      uint16_t expected_type_id)
{
    if (!host || h == CART_HANDLE_INVALID || expected_type_id == CART_TYPE_NONE) {
        return NULL;
    }
    const uint16_t idx = (uint16_t)(h & 0xFFFFu);
    const uint16_t gen = (uint16_t)(h >> 16u);
    if (!gen || idx >= host->handle_cap) return NULL;

    const cart_handle_entry_t *e = &host->handles[idx];
    if (!e->used || e->gen != gen || e->type_id != expected_type_id) return NULL;
    return e->ptr;
}

static cart_err_t release_handle(cart_host_t *host, cart_handle_t h, bool app_only)
{
    if (!host || h == CART_HANDLE_INVALID) return CART_ERR_INVALID;
    const uint16_t idx = (uint16_t)(h & 0xFFFFu);
    const uint16_t gen = (uint16_t)(h >> 16u);
    if (!gen || idx >= host->handle_cap) return CART_ERR_NOT_FOUND;

    cart_handle_entry_t *e = &host->handles[idx];
    cart_lock(host);
    if (!e->used || e->gen != gen) {
        cart_unlock(host);
        return CART_ERR_NOT_FOUND;
    }
    if (app_only && e->scope != (uint8_t)CART_SCOPE_APP) {
        cart_unlock(host);
        return CART_ERR_DENIED;
    }

    void *ptr = e->ptr;
    cart_handle_dtor_fn dtor = e->dtor;
    void *dtor_ctx = e->dtor_ctx;

    e->ptr = NULL;
    e->dtor = NULL;
    e->dtor_ctx = NULL;
    e->type_id = CART_TYPE_NONE;
    e->used = 0u;
    e->gen = next_gen(e->gen);
    e->next_free = host->handle_free_head;
    host->handle_free_head = idx;
    if (host->handle_used > 0u) --host->handle_used;
    cart_unlock(host);

    if (dtor) dtor(ptr, dtor_ctx);
    return CART_OK;
}

cart_err_t cart_handle_release(cart_host_t *host, cart_handle_t h)
{
    return release_handle(host, h, false);
}

cart_err_t cart_handle_release_app(cart_host_t *host, cart_handle_t h)
{
    return release_handle(host, h, true);
}

void cart_handle_reap_scope(cart_host_t *host, cart_scope_t scope)
{
    for (uint32_t i = 0; i < host->handle_cap; ++i) {
        cart_handle_entry_t *e = &host->handles[i];
        if (!e->used || e->scope != (uint8_t)scope) continue;

        void *ptr = e->ptr;
        cart_handle_dtor_fn dtor = e->dtor;
        void *dtor_ctx = e->dtor_ctx;

        e->ptr = NULL;
        e->dtor = NULL;
        e->dtor_ctx = NULL;
        e->type_id = CART_TYPE_NONE;
        e->used = 0u;
        e->gen = next_gen(e->gen);
        e->next_free = host->handle_free_head;
        host->handle_free_head = (uint16_t)i;
        if (host->handle_used > 0u) --host->handle_used;

        if (dtor) dtor(ptr, dtor_ctx);
    }
}
