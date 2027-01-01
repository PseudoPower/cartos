#ifndef STARSAND_H
#define STARSAND_H

#include "cart_guest.h"

enum { COLS = 8, ROWS = 14, STONES = 3, SIGNS = 4 };
typedef struct {
    int x, y, turn;
    uint8_t sign[STONES];
} cluster_t;

typedef struct {
    uint8_t well[ROWS][COLS];
    cluster_t active, next;
    uint32_t rng, score, cleared, chain;
    bool over, paused;
} sand_t;

void sand_start(sand_t *s, uint32_t seed);
void sand_action(sand_t *s, uint32_t key); /* 0 for a tick */
void sand_resolve(sand_t *s);
void sand_point(const cluster_t *c, int i, int *x, int *y);
int sand_distance(const sand_t *s);
uint32_t sand_period(const sand_t *s);

#endif
