#ifndef CARTOS_MOD_FILES_H
#define CARTOS_MOD_FILES_H

/* files v1: the names of one directory in a block of fixed size, charged to the
 * application from its first OPEN until it ends. OPEN runs asynchronously via
 * mod_files_tick() on the main thread. */
#include "cart_dir.h"
#include "cart_host.h"
#include "cart_files_v1.h"

typedef struct mod_files mod_files_t;

#define MOD_FILES_BYTES (64u * 1024u) /* most and default, some 2,000 names */

typedef struct {
    const cart_sys_hal_t *sys; /* heap, copied */
    cart_dir_api_t        dirs;
    uint32_t              bytes; /* 0 = MOD_FILES_BYTES, else 1 KiB to that */
} mod_files_cfg_t;

cart_err_t     mod_files_create(const mod_files_cfg_t *cfg, mod_files_t **out);
void           mod_files_destroy(mod_files_t *l); /* after host shutdown */
cart_service_t mod_files_service(mod_files_t *l);
/* Main thread, after pump. Completes one pending OPEN; true if a result was posted. */
bool           mod_files_tick(mod_files_t *l);

#endif /* CARTOS_MOD_FILES_H */
