/* make_wav FILE: 30 s of a quiet 440 Hz triangle, 16 bit, mono, 16 kHz. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { RATE = 16000, SECONDS = 30 };

static void put32(uint8_t *p, uint32_t v)
{
    for (uint32_t i = 0u; i < 4u; ++i) p[i] = (uint8_t)(v >> (8u * i));
}

int main(int argc, char **argv)
{
    if (argc != 2) return 1;
    FILE *f = fopen(argv[1], "wb");
    if (!f) return 1;
    const uint32_t bytes = (uint32_t)RATE * SECONDS * 2u;
    uint8_t h[44] = "RIFF....WAVEfmt ";
    put32(h + 4, 36u + bytes);
    put32(h + 16, 16u);
    put32(h + 20, 1u | 1u << 16u);
    put32(h + 24, RATE);
    put32(h + 28, RATE * 2u);
    put32(h + 32, 2u | 16u << 16u);
    memcpy(h + 36, "data", 4u);
    put32(h + 40, bytes);
    int ok = fwrite(h, 1u, sizeof(h), f) == sizeof(h);
    for (uint32_t i = 0u; ok && i < (uint32_t)RATE * SECONDS; ++i) {
        const int32_t phase = (int32_t)(i * 440u % RATE);
        const int32_t v = (phase < RATE / 2 ? phase : RATE - phase) - RATE / 4;
        const uint16_t s = (uint16_t)(int16_t)v;
        const uint8_t b[2] = {(uint8_t)s, (uint8_t)(s >> 8u)};
        ok = fwrite(b, 1u, 2u, f) == 2u;
    }
    return fclose(f) == 0 && ok ? 0 : 1;
}
