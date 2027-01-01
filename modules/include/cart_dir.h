#ifndef CARTOS_DIR_H
#define CARTOS_DIR_H

/* Lists directories for modules, supplied by the port. Paths and limits are
 * those of cart_file.h, an empty one is the top. Called from the main thread. */
#include "cart_abi_types.h"

typedef struct {
    void *ctx;
    /* each() gets every entry that is a file or directory, in any order, and
     * returns false to stop. Links are left out. CART_ERR_NOT_FOUND also for a
     * path that is no directory. */
    cart_err_t (*scan)(void *ctx, const char *uri, size_t len,
                       bool (*each)(void *to, const char *name, bool is_dir), void *to);
} cart_dir_api_t;

#endif /* CARTOS_DIR_H */
