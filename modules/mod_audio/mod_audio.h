#ifndef CARTOS_MOD_AUDIO_H
#define CARTOS_MOD_AUDIO_H

/* audio v1: plays PCM WAV files (8, 16 or 24 bit, mono or stereo). The worker
 * keeps 300 ms queued in the output, so a switch of applications, which only
 * occupies the main thread, is not heard. Memory is charged to BACKGROUND from
 * PLAY until the track stops, ends or fails. */
#include "cart_file.h"
#include "cart_host.h"
#include "cart_pcm.h"
#include "cart_work.h"

typedef struct mod_audio mod_audio_t;

/* Buffers of the module and of the output together. */
#define MOD_AUDIO_BYTES (128u * 1024u)

typedef struct {
    const cart_sys_hal_t *sys; /* heap, clock and a lock of its own, copied */
    cart_file_api_t       files;
    cart_pcm_api_t        pcm;
    cart_notify_t         notify; /* asks for mod_audio_work() */
    uint8_t               volume; /* at the start, 0..100 */
} mod_audio_cfg_t;

cart_err_t     mod_audio_create(const mod_audio_cfg_t *cfg, mod_audio_t **out);
/* After the worker has stopped: silences the output and returns the charge. */
void           mod_audio_destroy(mod_audio_t *m);
cart_service_t mod_audio_service(mod_audio_t *m);
/* Worker thread. Returns when to call again, see cart_work.h. */
uint32_t       mod_audio_work(void *m);

#endif /* CARTOS_MOD_AUDIO_H */
