#ifndef CARTOS_PCM_H
#define CARTOS_PCM_H

/* Sound output for modules, supplied by the port: 16-bit interleaved samples
 * played in the order written. One thread makes all the calls. None blocks. */
#include "cart_abi_types.h"

typedef struct {
    void *ctx;
    /* One stream at a time. Plays as soon as there is something queued.
     * CART_ERR_VERSION for a format the device cannot do. */
    cart_err_t (*open)(void *ctx, uint32_t rate, uint16_t channels);
    void       (*close)(void *ctx); /* silence at once */
    /* All of it or, when there is no room, CART_ERR_BUSY. */
    cart_err_t (*write)(void *ctx, const int16_t *samples, size_t frames);
    size_t     (*queued)(void *ctx); /* frames written and not heard yet */
    void       (*pause)(void *ctx, bool on); /* keeps what is queued */
    void       (*clear)(void *ctx);  /* drops what is queued */
} cart_pcm_api_t;

#endif /* CARTOS_PCM_H */
