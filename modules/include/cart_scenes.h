#ifndef CARTOS_SCENES_H
#define CARTOS_SCENES_H

/* The scenes of all applications there are, one after the other. */
#include "cart_scene.h"

typedef struct {
    void *ctx;
    /* NULL behind the last. Two applications may name the same one. */
    const cart_scene_t *(*nth)(void *ctx, uint32_t index);
} cart_scenes_t;

#endif /* CARTOS_SCENES_H */
