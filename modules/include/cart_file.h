#ifndef CARTOS_FILE_H
#define CARTOS_FILE_H

/* Read-only files for modules, supplied by the port. A URI is a UTF-8 path
 * relative to the one place the product lets applications read from; the port
 * refuses to leave it. Every function may be called from any thread. */
#include "cart_abi_types.h"

typedef struct {
    void *ctx;
    /* uri is borrowed and not terminated. CART_ERR_DENIED for a path that leads
     * outside, CART_ERR_NOT_FOUND, CART_ERR_IO. */
    cart_err_t (*open)(void *ctx, const char *uri, size_t len, void **out_file, uint64_t *out_size);
    /* All n bytes or an error. */
    cart_err_t (*read_at)(void *ctx, void *file, uint64_t offset, void *dst, size_t n);
    void       (*close)(void *ctx, void *file);
} cart_file_api_t;

#endif /* CARTOS_FILE_H */
