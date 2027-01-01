#ifndef CARTOS_MOD_AUDIO_H
#define CARTOS_MOD_AUDIO_H

/* audio v1: plays MP3 and PCM WAV files (8, 16 or 24 bit, mono or stereo). The
 * worker keeps some sound queued in the output, so a switch of applications,
 * which only occupies the main thread, is not heard. Reading and decoding share
 * the worker: a read that takes longer than the queue lasts is heard, so a port
 * with slow storage reads ahead on its own. Memory is charged to BACKGROUND from
 * PLAY until the track stops, ends or fails. The worker needs 20 KiB of stack. */
#include "cart_file.h"
#include "cart_host.h"
#include "cart_pcm.h"
#include "cart_work.h"

typedef struct mod_audio mod_audio_t;

/* Buffers of the module and of the output together. */
#define MOD_AUDIO_BYTES     (128u * 1024u)
#define MOD_AUDIO_MIN_BYTES (20u * 1024u) /* the module alone */
#define MOD_AUDIO_QUEUE_MS  300u

typedef struct {
    const cart_sys_hal_t *sys; /* heap, clock and a lock of its own, copied */
    cart_file_api_t       files;
    cart_pcm_api_t        pcm;
    cart_notify_t         notify; /* asks for mod_audio_work() */
    uint8_t               volume; /* at the start, 0..100 */
    uint32_t              bytes;    /* charged per track, 0 = MOD_AUDIO_BYTES */
    uint32_t              queue_ms; /* kept in the output, 0 = MOD_AUDIO_QUEUE_MS */
} mod_audio_cfg_t;

cart_err_t     mod_audio_create(const mod_audio_cfg_t *cfg, mod_audio_t **out);
/* After the worker has stopped: silences the output and returns the charge. */
void           mod_audio_destroy(mod_audio_t *m);
cart_service_t mod_audio_service(mod_audio_t *m);
/* For keys of the host, main thread. The application in front hears of the volume. */
uint8_t        mod_audio_volume(mod_audio_t *m);
void           mod_audio_set_volume(mod_audio_t *m, cart_host_t *host, uint8_t volume); /* host may be NULL */
void           mod_audio_toggle(mod_audio_t *m); /* pauses or goes on, if a track is loaded */
/* Worker thread. Returns when to call again, see cart_work.h. */
uint32_t       mod_audio_work(void *m);

#endif /* CARTOS_MOD_AUDIO_H */
