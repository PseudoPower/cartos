#include "decoder.h"

#include <string.h>

_Static_assert(MP3_IN_BYTES >= MP3_FRAME_MAX * 6u, "a block of 24-bit stereo");

cart_err_t decoder_open(decoder_t *d, const cart_file_api_t *files, void *file, uint64_t size, decoder_buf_t *buf)
{
    *d = (decoder_t){.files = files, .file = file};
    uint8_t head[4] = {0};
    if (size < sizeof(head)) return CART_ERR_FAULT;
    cart_err_t err = files->read_at(files->ctx, file, 0u, head, sizeof(head));
    if (err != CART_OK) return err;
    d->is_mp3 = memcmp(head, "RIFF", 4u) != 0;
    if (d->is_mp3) {
        err = mp3_open(&d->mp3, files, file, size, buf->in, buf->state);
        d->rate = d->mp3.rate;
        d->channels = d->mp3.channels;
        d->frames = d->mp3.frames;
    } else {
        err = wav_open(files, file, size, &d->wav);
        d->rate = d->wav.rate;
        d->channels = d->wav.channels;
        d->frames = d->wav.frames;
    }
    return err;
}

cart_err_t decoder_read(decoder_t *d, decoder_buf_t *buf, size_t *n, bool *end)
{
    if (d->is_mp3) return mp3_read(&d->mp3, d->files, d->file, buf->in, buf->state, buf->out, n, end);
    const wav_t *w = &d->wav;
    *n = w->frames - d->next < MP3_FRAME_MAX ? w->frames - d->next : MP3_FRAME_MAX;
    *end = *n == 0u;
    if (*end) return CART_OK;
    const cart_err_t err = d->files->read_at(d->files->ctx, d->file, w->data + (uint64_t)d->next * w->frame_bytes,
                                             buf->in, *n * w->frame_bytes);
    if (err != CART_OK) return err;
    wav_convert(w, buf->in, buf->out, *n);
    d->next += (uint32_t)*n;
    return CART_OK;
}

void decoder_seek(decoder_t *d, decoder_buf_t *buf, uint32_t frame)
{
    if (d->is_mp3) mp3_seek(&d->mp3, frame, buf->state);
    else d->next = frame < d->wav.frames ? frame : d->wav.frames;
}
