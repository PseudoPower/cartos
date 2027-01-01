#ifndef CARTOS_PROFILE_H
#define CARTOS_PROFILE_H

#include "cart_host.h"

/* Product presets: memory ceilings plus the services a product means to carry.
 * Constant data; copy and edit one for a product of your own.
 *
 *   cfg.memory = cart_profile_reader.memory;
 *   host = cart_host_create(&cfg);
 *   cart_register_service(host, &catalog, NULL);           extras, e.g. catalog v1
 *   cart_profile_assemble(host, &cart_profile_reader, ...);
 *   cart_registry_check(host, &registry, fallback_id, ...); must pass
 *   cart_host_start(...);
 *
 * The byte figures are starting points to be revised on real hardware. */
#define CART_PROFILE_MAX_SERVICES 32u

typedef struct {
    const char       *name;
    uint16_t          version;
    bool              required; /* false: the product runs without it */
    cart_mem_policy_t memory;
} cart_profile_service_t;

typedef struct {
    const char                   *name;
    cart_mem_profile_t            memory;
    const cart_profile_service_t *services;
    uint8_t                       count;
} cart_profile_t;

extern const cart_profile_t cart_profile_minimal;
extern const cart_profile_t cart_profile_standard;
extern const cart_profile_t cart_profile_reader;
extern const cart_profile_t cart_profile_audio;
extern const cart_profile_t cart_profile_desktop;
extern const cart_profile_t cart_profile_player;
extern const cart_profile_t cart_profile_paper;

/* Registers the implementations a product has, under the profile's memory
 * policies (the one inside each impl is ignored). Nothing is registered unless
 * the whole set is acceptable:
 *   CART_ERR_NOT_FOUND  a required service has no implementation
 *   CART_ERR_INVALID    an implementation the profile does not list, a repeated
 *                       one, or a malformed profile
 *   CART_ERR_OVERFLOW   storage_cap < impl_count
 * A later registration error (e.g. one already registered by hand) leaves the
 * host partly filled: destroy it. out_missing (optional) gets bit i for each
 * services[i] without an implementation, required or not.
 * storage receives the final descriptors and must outlive the host. */
cart_err_t cart_profile_assemble(cart_host_t *host, const cart_profile_t *profile,
                                 const cart_service_t *impls, size_t impl_count,
                                 cart_service_t *storage, size_t storage_cap,
                                 uint32_t *out_missing);

#endif /* CARTOS_PROFILE_H */
