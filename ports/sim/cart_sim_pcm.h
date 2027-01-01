#ifndef CARTOS_SIM_PCM_H
#define CARTOS_SIM_PCM_H

/* A sound card without sound: plays what it is given at the pace of a clock and
 * notices when it runs dry. One thread, except for the counters. */
#include "cart_pcm.h"
#include "cart_listen.h"

#include <stdatomic.h>

typedef struct {
    uint64_t (*now_us)(void *clock);
    void      *clock;
    uint32_t   rate; /* 0 = closed */
    uint16_t   channels;
    bool       paused;
    bool       dry;      /* had sound and ran out */
    uint64_t   since;    /* clock at which played_part was true */
    uint64_t   part;     /* frames played since then */
    size_t     queue;    /* frames */
    /* Results. */
    atomic_uint gaps;    /* times sound came after silence within a stream */
    atomic_uint opens;
    atomic_uint closes;
    atomic_ullong frames; /* played in all */
    /* Optional record of everything written, in order. */
    int16_t   *tape;
    size_t     tape_cap; /* samples */
    size_t     tape_len;
} cart_sim_pcm_t;

void           cart_sim_pcm_init(cart_sim_pcm_t *s, uint64_t (*now_us)(void *clock), void *clock);
cart_pcm_api_t cart_sim_pcm_interface(cart_sim_pcm_t *s);
/* A tone that wanders with the clock, as long as something plays: nothing that was
 * written is kept. */
cart_listen_t   cart_sim_pcm_listen(cart_sim_pcm_t *s);

#endif /* CARTOS_SIM_PCM_H */
