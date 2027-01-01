#ifndef CARTOS_MOD_CATALOG_H
#define CARTOS_MOD_CATALOG_H

#include "cart_registry.h"

/* catalog v1 over the registry the loader uses. Checks each app under its own
 * ID, never the caller's. Allocates nothing. Keep `reg` alive through destroy. */
cart_service_t cart_mod_catalog_service(const cart_registry_t *reg);

#endif /* CARTOS_MOD_CATALOG_H */
