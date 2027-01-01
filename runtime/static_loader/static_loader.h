#ifndef CARTOS_STATIC_LOADER_H
#define CARTOS_STATIC_LOADER_H

#include "cart_registry.h"

/* Active app, pending switch and a fallback candidate, with one to spare. */
#define CART_STATIC_LOADER_SLOTS 4u

/* Two-stage loader over a registry. Everything is already in memory, so each
 * poll is READY at once. An unknown ID fails synchronously in begin_inspect. */
typedef struct {
    const cart_registry_t *reg;
    struct {
        uint32_t                 load_id; /* 0 = free */
        const cart_static_app_t *app;
        bool                     body;
    } slots[CART_STATIC_LOADER_SLOTS];
} cart_static_loader_t;

void              cart_static_loader_init(cart_static_loader_t *l, const cart_registry_t *reg);
cart_app_loader_t cart_static_loader_interface(cart_static_loader_t *l);

/* Loads not yet released. Zero after shutdown. */
uint32_t cart_static_loader_live(const cart_static_loader_t *l);

#endif /* CARTOS_STATIC_LOADER_H */
