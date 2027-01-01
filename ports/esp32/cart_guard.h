#ifndef CARTOS_GUARD_H
#define CARTOS_GUARD_H

/* What a product wants done around an access, such as keeping the card powered or
 * the processor fast. enter may refuse. Both may be NULL. */
#include <stdbool.h>

typedef struct {
    bool (*enter)(void *ctx);
    void (*leave)(void *ctx);
    void  *ctx;
} cart_guard_t;

static inline bool cart_guard_enter(const cart_guard_t *g) { return !g->enter || g->enter(g->ctx); }
static inline void cart_guard_leave(const cart_guard_t *g) { if (g->leave) g->leave(g->ctx); }

#endif /* CARTOS_GUARD_H */
