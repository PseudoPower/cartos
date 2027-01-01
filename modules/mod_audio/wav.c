#include "wav.h"

#include <string.h>

static uint32_t u16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8u; }
static uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16u; }

cart_err_t wav_open(const cart_file_api_t *files, void *file, uint64_t size, wav_t *out)
{
    uint8_t b[26];
    if (size < 12u) return CART_ERR_FAULT;
    cart_err_t err = files->read_at(files->ctx, file, 0u, b, 12u);
    if (err != CART_OK) return err;
    if (memcmp(b, "RIFF", 4u) != 0 || memcmp(b + 8, "WAVE", 4u) != 0) return CART_ERR_FAULT;

    *out = (wav_t){0};
    uint64_t at = 12u;
    for (uint32_t chunks = 0u; chunks < 64u && size - at >= 8u; ++chunks) {
        err = files->read_at(files->ctx, file, at, b, 8u);
        if (err != CART_OK) return err;
        at += 8u;
        uint64_t len = u32(b + 4);
        if (memcmp(b, "fmt ", 4u) == 0) {
            if (len < 16u || len > size - at) return CART_ERR_FAULT;
            const size_t n = len < 26u ? 16u : 26u;
            err = files->read_at(files->ctx, file, at, b, n);
            if (err != CART_OK) return err;
            uint32_t format = u16(b);
            if (format == 0xFFFEu && n == 26u) format = u16(b + 24); /* extensible */
            out->channels = (uint16_t)u16(b + 2);
            out->rate = u32(b + 4);
            out->frame_bytes = (uint16_t)u16(b + 12);
            const uint32_t bits = u16(b + 14);
            if (format != 1u || (bits != 8u && bits != 16u && bits != 24u) || out->channels < 1u ||
                out->channels > 2u || out->rate < 8000u || out->rate > 96000u) {
                return CART_ERR_VERSION;
            }
            out->sample_bytes = (uint16_t)(bits / 8u);
            if (out->frame_bytes != out->sample_bytes * out->channels) return CART_ERR_FAULT;
        } else if (memcmp(b, "data", 4u) == 0) {
            if (out->rate == 0u) return CART_ERR_FAULT;
            if (len > size - at) len = size - at; /* cut short, or written while streaming */
            out->data = at;
            out->frames = (uint32_t)(len / out->frame_bytes);
            return out->frames != 0u ? CART_OK : CART_ERR_FAULT;
        }
        len += len & 1u;
        if (len > size - at) break;
        at += len;
    }
    return CART_ERR_FAULT;
}

void wav_convert(const wav_t *w, const uint8_t *in, int16_t *out, size_t frames, int32_t volume)
{
    for (size_t i = 0u; i < frames * w->channels; ++i, in += w->sample_bytes) {
        int32_t s;
        if (w->sample_bytes == 1u) {
            s = ((int32_t)in[0] - 128) * 256;
        } else {
            s = (int32_t)u16(in + w->sample_bytes - 2u);
            if (s >= 32768) s -= 65536;
        }
        out[i] = (int16_t)(s * volume / 256);
    }
}
