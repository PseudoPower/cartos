#ifndef CARTOS_MP3_H
#define CARTOS_MP3_H

/* MPEG 1, 2 and 2.5 Layer III in a file: tags around it, length and seeking by
 * the Xing, Info or VBRI header if there is one, else by bit rate. */
#include "cart_file.h"

#define MP3_IN_BYTES 8192u

typedef struct {
    uint32_t rate;
    uint16_t channels;
    uint16_t frame_samples;
    uint32_t frames;        /* samples per channel in all, possibly an estimate */
    uint64_t data, end;     /* frames lie between these offsets */
    uint64_t file_at;       /* offset of the next byte to read */
    uint32_t pos, len;      /* unread part of the input buffer */
    bool     lost;          /* in[pos] may be anywhere in a frame */
    bool     has_toc;
    uint8_t  toc[100];      /* byte position in 1/256 of toc_bytes for each percent of time */
    uint64_t toc_from, toc_bytes;
} mp3_t;

/* in: MP3_IN_BYTES, kept between the calls. state: see mp3_dec.h.
 * CART_ERR_FAULT if nothing like MP3 is found, or the error of the file. */
cart_err_t mp3_open(mp3_t *m, const cart_file_api_t *files, void *file, uint64_t size, uint8_t *in, void *state);
/* The next frame. *n = 0 without *end: damaged data was skipped, call again. */
cart_err_t mp3_read(mp3_t *m, const cart_file_api_t *files, void *file, uint8_t *in, void *state,
                    int16_t *out, size_t *n, bool *end);
/* To the sample at, as well as the file lets us. */
void       mp3_seek(mp3_t *m, uint32_t at, void *state);

#endif /* CARTOS_MP3_H */
