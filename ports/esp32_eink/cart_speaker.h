#ifndef CARTOS_SPEAKER_H
#define CARTOS_SPEAKER_H

/* Sound on the speaker of an eink_bsp board, at the one rate the board has: both
 * channels are mixed, and other rates are converted with what is too high for the
 * board's rate taken out. The speaker and its amplifier run only while there is
 * something to play, and a little longer. */
#include "cart_guard.h"
#include "cart_host.h"
#include "cart_pcm.h"

#include "bsp_audio.h"

#include <stdatomic.h>

#define CART_SPEAKER_TAPS    96u
#define CART_SPEAKER_PHASES  32u
#define CART_SPEAKER_BLOCK   256u
#define CART_SPEAKER_RING    32768u /* frames at the board's rate, a power of two */
#define CART_SPEAKER_BUFFERS 8u    /* most a board may have */

typedef struct {
    cart_sys_hal_t     sys;       /* clock, and a lock of its own */
    const bsp_audio_t *audio;
    cart_guard_t       running;   /* held while the speaker is on. Any task. */
    uint32_t           linger_ms; /* on, after the last sound */
} cart_speaker_cfg_t;

/* About 72 KiB. The interrupt reads and writes it, external memory will do. */
typedef struct {
    cart_speaker_cfg_t cfg;
    /* Under the lock. */
    bool        is_open, paused, on;
    uint64_t    idle_since;
    /* The audio thread's. */
    uint32_t    rate; /* 0 = no filter yet */
    uint16_t    channels;
    uint64_t    step, at; /* input frames per output frame and the next one's place in mono, 32.32 */
    uint32_t    have;      /* in mono */
    uint32_t    dries_seen;
    int16_t     mono[CART_SPEAKER_TAPS + CART_SPEAKER_BLOCK];
    int16_t     filter[CART_SPEAKER_PHASES + 1u][CART_SPEAKER_TAPS]; /* Q14 */
    /* Shared with the interrupt: counts of frames that only grow. Each has one writer. */
    atomic_uint written, floor;      /* the audio thread. What is before floor was dropped. */
    atomic_uint taken, heard, dries; /* the interrupt */
    atomic_bool halted;
    atomic_uint factor; /* 256 = as written */
    uint32_t    past[CART_SPEAKER_BUFFERS]; /* taken, after filling each of the buffers */
    uint32_t    oldest, waited;
    bool        low;  /* waits until there is enough to go on without stopping again */
    atomic_uint gaps; /* times sound came late, for reports */
    int16_t     ring[CART_SPEAKER_RING];
} cart_speaker_t;

cart_err_t     cart_speaker_init(cart_speaker_t *s, const cart_speaker_cfg_t *cfg);
cart_pcm_api_t cart_speaker_pcm(cart_speaker_t *s);
/* Any task, regularly: turns the speaker off once it is not needed, or with now at
 * once, as before sleep. Milliseconds until it wants to be called again. */
uint32_t       cart_speaker_rest(cart_speaker_t *s, bool now);

#endif /* CARTOS_SPEAKER_H */
