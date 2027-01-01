#ifndef CARTOS_MP3_DEC_H
#define CARTOS_MP3_DEC_H

/* The one file that knows the decoder library. Another one goes behind the same
 * two functions. */
#include <stddef.h>
#include <stdint.h>

#define MP3_STATE_BYTES  6672u
#define MP3_FRAME_MAX    1152u /* samples per channel in one frame */

typedef struct {
    uint32_t rate;     /* 0 = no frame in the input */
    uint16_t channels;
} mp3_dec_info_t;

/* state: MP3_STATE_BYTES, aligned to 8. */
void   mp3_dec_reset(void *state);
/* The first frame in the input. Returns samples per channel, 0 for a frame that
 * cannot be decoded, for instance one that needs data from before a seek.
 * out holds MP3_FRAME_MAX stereo frames. Takes 17 KiB of stack. */
size_t mp3_dec_frame(void *state, const uint8_t *in, size_t len, int16_t *out, mp3_dec_info_t *info);

#endif /* CARTOS_MP3_DEC_H */
