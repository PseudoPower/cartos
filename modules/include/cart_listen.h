#ifndef CARTOS_LISTEN_H
#define CARTOS_LISTEN_H

/* A look at the sound that is heard now, for pictures that follow it. Supplied by
 * the port, called on the main thread while another one writes the sound. */
#include "cart_abi_types.h"

typedef struct {
    void *ctx;
    /* The next n samples to be heard, channels mixed, silence where there is no
     * more. False, with mono left alone, while nothing sounds. */
    bool (*read)(void *ctx, int16_t *mono, size_t n, uint32_t *rate);
} cart_listen_t;

#endif /* CARTOS_LISTEN_H */
