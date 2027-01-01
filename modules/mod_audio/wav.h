#ifndef CARTOS_WAV_H
#define CARTOS_WAV_H

#include "cart_file.h"

typedef struct {
    uint32_t rate;
    uint16_t channels;
    uint16_t sample_bytes; /* 1, 2 or 3 */
    uint16_t frame_bytes;
    uint64_t data;         /* offset of the first frame */
    uint32_t frames;
} wav_t;

/* CART_ERR_FAULT if this is no WAV file, CART_ERR_VERSION for an encoding we
 * do not play, or the error of the file. */
cart_err_t wav_open(const cart_file_api_t *files, void *file, uint64_t size, wav_t *out);
/* volume 0..256 */
void wav_convert(const wav_t *w, const uint8_t *in, int16_t *out, size_t frames, int32_t volume);

#endif /* CARTOS_WAV_H */
