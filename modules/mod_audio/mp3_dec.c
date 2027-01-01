#include "mp3_dec.h"

/* The same scalar code everywhere, so a computer plays the samples a device plays. */
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

_Static_assert(sizeof(mp3dec_t) <= MP3_STATE_BYTES && _Alignof(mp3dec_t) <= 8u, "decoder state");
_Static_assert(MINIMP3_MAX_SAMPLES_PER_FRAME == MP3_FRAME_MAX * 2u, "decoder output");

void mp3_dec_reset(void *state) { mp3dec_init((mp3dec_t *)state); }

size_t mp3_dec_frame(void *state, const uint8_t *in, size_t len, int16_t *out, mp3_dec_info_t *info)
{
    mp3dec_frame_info_t f = {0};
    const int n = mp3dec_decode_frame((mp3dec_t *)state, in, (int)len, out, &f);
    const int known = f.hz != 0 && f.layer == 3;
    *info = (mp3_dec_info_t){
        .rate = known ? (uint32_t)f.hz : 0u, .channels = (uint16_t)f.channels
    };
    return known && n > 0 ? (size_t)n : 0u;
}
