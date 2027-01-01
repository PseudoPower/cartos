#ifndef CARTOS_MOD_LIBRARY_H
#define CARTOS_MOD_LIBRARY_H

/* library v1: one directory of music in a block of fixed size, charged to the
 * application from its first OPEN until it ends. OPEN reads the directory in
 * the call, on the main thread. */
#include "cart_dir.h"
#include "cart_host.h"
#include "cart_library_v1.h"

typedef struct mod_library mod_library_t;

#define MOD_LIBRARY_BYTES (64u * 1024u) /* most and default, some 2,000 names */

typedef struct {
    const cart_sys_hal_t *sys; /* heap, copied */
    cart_dir_api_t        dirs;
    uint32_t              bytes; /* 0 = MOD_LIBRARY_BYTES, else 1 KiB to that */
} mod_library_cfg_t;

cart_err_t     mod_library_create(const mod_library_cfg_t *cfg, mod_library_t **out);
void           mod_library_destroy(mod_library_t *l); /* after host shutdown */
cart_service_t mod_library_service(mod_library_t *l);

#endif /* CARTOS_MOD_LIBRARY_H */
