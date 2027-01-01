#ifndef CARTOS_WORK_H
#define CARTOS_WORK_H

/* Background work without threads in the module. The port calls a module's work
 * function from one thread at a time; the result is how many microseconds may
 * pass before the next call. The module asks for an earlier one through the
 * notify callback it was given, which may be called from any thread. */
#include <stdint.h>

#define CART_WORK_NOW  0u
#define CART_WORK_IDLE UINT32_MAX /* nothing to do until notified */

typedef struct {
    void (*fn)(void *ctx);
    void *ctx;
} cart_notify_t;

static inline void cart_notify(const cart_notify_t *n)
{
    if (n->fn) n->fn(n->ctx);
}

#endif /* CARTOS_WORK_H */
