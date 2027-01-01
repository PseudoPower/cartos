#ifndef CARTOS_DECODER_H
#define CARTOS_DECODER_H

/* One open music file, whatever its format. The content decides, not the name. */
#include "mp3.h"
#include "mp3_dec.h"
#include "wav.h"

typedef struct {
    _Alignas(8) uint8_t state[MP3_STATE_BYTES];
    uint8_t in[MP3_IN_BYTES];
    int16_t out[MP3_FRAME_MAX * 2u];
} decoder_buf_t;

typedef struct {
    const cart_file_api_t *files;
    void    *file;     /* owned by the caller */
    uint32_t rate;
    uint16_t channels;
    uint32_t frames;   /* for an MP3 without an index an estimate */
    bool     is_mp3;
    uint32_t next;     /* WAV: frame to read */
    wav_t    wav;
    mp3_t    mp3;
} decoder_t;

cart_err_t decoder_open(decoder_t *d, const cart_file_api_t *files, void *file, uint64_t size, decoder_buf_t *buf);
/* Up to MP3_FRAME_MAX frames into buf->out. *n = 0 without *end: call again. */
cart_err_t decoder_read(decoder_t *d, decoder_buf_t *buf, size_t *n, bool *end);
void       decoder_seek(decoder_t *d, decoder_buf_t *buf, uint32_t frame);

#endif /* CARTOS_DECODER_H */
