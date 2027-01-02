#ifndef CARTOS_STORE_H
#define CARTOS_STORE_H

/* New files for modules, supplied by the port, in the place and under the rules of
 * cart_file.h. A file has its name only once it is complete, so what has a name
 * can be relied on, also after a loss of power. Every function may be called from
 * any thread, for one file from one at a time. CART_ERR_QUOTA when the volume is
 * full. */
#include "cart_abi_types.h"

typedef struct {
    void *ctx;
    /* Makes the directories on the way and replaces a file left over under this
     * name, which is that of unfinished work. */
    cart_err_t (*create)(void *ctx, const char *path, size_t len, void **out_file);
    cart_err_t (*write_at)(void *ctx, void *file, uint64_t offset, const void *src, size_t n);
    /* Lets go of the file in any case. With a name it gets that one, in the
     * directory it is in or above, in place of any other file; without, or after a
     * failure, it is gone. */
    cart_err_t (*finish)(void *ctx, void *file, const char *name, size_t len);
    /* A file, or a directory with nothing in it. */
    cart_err_t (*remove)(void *ctx, const char *path, size_t len);
} cart_store_api_t;

#endif /* CARTOS_STORE_H */
