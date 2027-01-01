/* Damaged music files from a fixed seed: whatever is in them, opening, reading
 * and seeking stay inside their buffers and come to an end. */
#include "decoder.h"
#include "mp3_gen.h"

#include <stdio.h>
#include <string.h>

#undef NDEBUG
#include <assert.h>

enum { CAP = 64 * 1024, ROUNDS = 1500 };

static uint8_t  clean[CAP], image[CAP];
static size_t   image_len;
static uint32_t seed = 0x2F6E2B1u;

static uint32_t any(uint32_t below)
{
    seed ^= seed << 13u;
    seed ^= seed >> 17u;
    seed ^= seed << 5u;
    return seed % below;
}

static cart_err_t read_at(void *ctx, void *file, uint64_t offset, void *dst, size_t n)
{
    (void)ctx; (void)file;
    assert(offset <= image_len && n <= image_len - offset); /* never asks for more than there is */
    memcpy(dst, image + offset, n);
    return CART_OK;
}

static size_t original(uint32_t i)
{
    static const uint32_t rates[] = {44100u, 48000u, 32000u, 22050u, 24000u, 16000u, 11025u, 12000u, 8000u};
    if (i % 8u == 7u) { /* a WAV */
        static const uint8_t head[44] = "RIFF\x24\x40\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0\x44\xAC\0\0\x10\xB1\x02\0\x04\0\x10\0data\0\x40\0";
        memcpy(clean, head, sizeof(head));
        for (uint32_t k = 44u; k < 16384u; ++k) clean[k] = (uint8_t)any(256u);
        return 16384u;
    }
    const gen_mp3_t g = {
        .rate = rates[any(9u)], .channels = 1u + any(2u), .frames = 1u + any(40u), .loud_to = 40u, .kbps = 160u,
        .index = (gen_index_t)any(4u), .reservoir = any(2u) != 0u, .crc = any(2u) != 0u,
        .id3v2 = any(3u) == 0u ? 1u + any(3000u) : 0u, .id3v1 = any(2u) != 0u, .ape = any(2u) != 0u
    };
    return gen_mp3(&g, clean, sizeof(clean));
}

static void damage(size_t n)
{
    memcpy(image, clean, n);
    image_len = n;
    switch (any(4u)) {
    case 0: /* single bits, most of them where the headers are */
        for (uint32_t k = any(40u); k > 0u; --k) image[any(any(2u) ? (uint32_t)n : 200u) % n] ^= (uint8_t)(1u << any(8u));
        break;
    case 1: { /* a stretch of noise */
        const uint32_t from = any((uint32_t)n), len = any(4000u);
        for (uint32_t k = from; k < n && k < from + len; ++k) image[k] = (uint8_t)any(256u);
        break;
    }
    case 2: /* cut short */
        image_len = any((uint32_t)n + 1u);
        break;
    default: { /* a piece missing */
        const uint32_t from = any((uint32_t)n), len = any((uint32_t)n - from + 1u);
        memmove(image + from, image + from + len, n - from - len);
        image_len = n - len;
        break;
    }
    }
}

int main(void)
{
    static decoder_buf_t buf;
    const cart_file_api_t files = {.read_at = read_at};
    uint32_t opened = 0u;
    for (uint32_t i = 0u; i < ROUNDS; ++i) {
        damage(original(i));
        decoder_t d;
        const cart_err_t err = decoder_open(&d, &files, NULL, image_len, &buf);
        if (err != CART_OK) {
            assert(err == CART_ERR_FAULT || err == CART_ERR_VERSION);
            continue;
        }
        ++opened;
        assert(d.rate >= 8000u && d.rate <= 96000u && d.channels >= 1u && d.channels <= 2u && d.frames != 0u);
        for (uint32_t pass = 0u; pass < 3u; ++pass) {
            bool end = false;
            /* No call is without progress, so bytes bound the calls. */
            for (uint32_t calls = 0u; !end; ++calls) {
                size_t n = 0u;
                assert(calls <= image_len + 1u);
                assert(decoder_read(&d, &buf, &n, &end) == CART_OK && n <= MP3_FRAME_MAX && (!end || n == 0u));
            }
            decoder_seek(&d, &buf, any(d.frames) + any(2u));
        }
    }
    (void)printf("%u of %u files opened\n", opened, (unsigned)ROUNDS);
    assert(opened > ROUNDS / 3u);
    return 0;
}
