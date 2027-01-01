#include "mp3_gen.h"

#include <string.h>

#undef NDEBUG
#include <assert.h>

enum { LINE = 40, GAIN = 196, MAIN_BYTES = 40 };

typedef struct { uint8_t *p; size_t bit; } bits_t;

static void put(bits_t *b, uint32_t v, uint32_t n)
{
    while (n-- > 0u) {
        if ((v >> n & 1u) != 0u) b->p[b->bit / 8u] |= (uint8_t)(0x80u >> (b->bit % 8u));
        ++b->bit;
    }
}

static void be(uint8_t *p, uint32_t v, uint32_t n) { while (n-- > 0u) *p++ = (uint8_t)(v >> (8u * n)); }

static uint32_t version_of(uint32_t rate) { return rate >= 32000u ? 1u : rate >= 16000u ? 2u : 3u; }
uint32_t gen_frame_samples(const gen_mp3_t *g) { return version_of(g->rate) == 1u ? 1152u : 576u; }
static uint32_t side_bytes(const gen_mp3_t *g)
{
    return version_of(g->rate) == 1u ? (g->channels == 1u ? 17u : 32u) : g->channels == 1u ? 9u : 17u;
}

static bool loud(const gen_mp3_t *g, uint32_t i) { return i >= g->loud_from && i < g->loud_to; }

static void header(const gen_mp3_t *g, uint32_t kbps, bool pad, uint8_t *p)
{
    static const uint16_t k1[] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
    static const uint16_t k2[] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
    const uint32_t v = version_of(g->rate), base = g->rate << (v - 1u);
    uint32_t r = 1u;
    while (r < 15u && (v == 1u ? k1[r] : k2[r]) != kbps) ++r;
    assert(r < 15u && (base == 44100u || base == 48000u || base == 32000u));
    const uint32_t f = base == 44100u ? 0u : base == 48000u ? 1u : 2u;
    p[0] = 0xFFu;
    p[1] = (uint8_t)(0xE0u | (v == 1u ? 3u : v == 2u ? 2u : 0u) << 3u | 1u << 1u | (g->crc ? 0u : 1u));
    p[2] = (uint8_t)(r << 4u | f << 2u | (pad ? 2u : 0u));
    p[3] = (uint8_t)(g->channels == 1u ? 0xC0u : 0u);
}

/* Side information and the data it describes, one tone or nothing. */
static void content(const gen_mp3_t *g, bool on, uint32_t begin, uint8_t *side, uint8_t *data)
{
    const bool one = version_of(g->rate) == 1u;
    const uint32_t parts = (one ? 2u : 1u) * g->channels, pairs = LINE / 2u;
    bits_t s = {side, 0u}, d = {data, 0u};
    put(&s, begin, one ? 9u : 8u);
    put(&s, 0u, one ? (g->channels == 1u ? 5u + 4u : 3u + 8u) : g->channels);
    for (uint32_t i = 0u; i < parts; ++i) {
        put(&s, on ? pairs + 3u : 0u, 12u);
        put(&s, on ? pairs + 1u : 0u, 9u);
        put(&s, on ? GAIN : 0u, 8u);
        put(&s, 0u, one ? 4u + 1u : 9u + 1u); /* no scale factors, long blocks */
        put(&s, 1u << 10u | 1u << 5u | 1u, 15u); /* Huffman table 1 */
        put(&s, 0u, one ? 7u + 3u : 7u + 2u);
        if (!on) continue;
        for (uint32_t k = 0u; k < pairs; ++k) put(&d, 1u, 1u); /* 0 0 */
        put(&d, 1u, 2u); /* 1 0 */
        put(&d, 0u, 1u); /* plus */
    }
    assert(s.bit == 8u * side_bytes(g) && d.bit <= 8u * MAIN_BYTES);
}

size_t gen_mp3(const gen_mp3_t *g, uint8_t *out, size_t cap)
{
    const uint32_t samples = gen_frame_samples(g), side = side_bytes(g), head = 4u + (g->crc ? 2u : 0u);
    size_t at = 0u;
    memset(out, 0, cap);
    if (g->id3v2 != 0u) {
        memcpy(out, "ID3\x04", 4u);
        for (uint32_t i = 0u; i < 4u; ++i) out[6u + i] = (uint8_t)(g->id3v2 >> (7u * (3u - i)) & 0x7Fu);
        assert(cap > 10u + g->id3v2);
        for (uint32_t i = 0u; i < g->id3v2; ++i) out[10u + i] = (uint8_t)(i % 3u == 0u ? 0xFFu : 0xFBu); /* looks like sync */
        at = 10u + g->id3v2;
    }

    const size_t first = at;
    static uint32_t start[20000];
    const uint32_t total = g->frames + (g->index != GEN_NO_INDEX ? 1u : 0u);
    assert(total < 20000u);
    uint64_t owed = 0u;
    for (uint32_t i = 0u; i < total; ++i) {
        const bool is_index = g->index != GEN_NO_INDEX && i == 0u;
        const uint32_t n = i - (total - g->frames); /* which of the real ones */
        const uint32_t kbps = is_index ? (version_of(g->rate) == 1u ? 128u : 80u)
                              : loud(g, n) && g->kbps_loud != 0u ? g->kbps_loud : g->kbps;
        const uint32_t exact = samples / 8u * kbps * 1000u;
        uint32_t bytes = exact / g->rate;
        owed += exact % g->rate;
        const bool pad = owed >= g->rate;
        if (pad) owed -= g->rate;
        bytes += pad ? 1u : 0u;
        assert(at + bytes <= cap);
        uint8_t *p = out + at;
        start[i] = (uint32_t)(at - first);
        header(g, kbps, pad, p);
        if (!is_index) {
            const bool borrow = g->reservoir && n != 0u;
            assert(bytes >= head + side + (g->reservoir ? 2u : 1u) * MAIN_BYTES);
            content(g, loud(g, n), borrow ? MAIN_BYTES : 0u, p + head, borrow ? p - MAIN_BYTES : p + head + side);
        }
        at += bytes;
    }

    uint8_t *p = out + first + head + side;
    const uint32_t size = (uint32_t)(at - first);
    if (g->index == GEN_XING || g->index == GEN_XING_BARE) {
        memcpy(p, "Xing", 4u);
        if (g->index == GEN_XING) {
            be(p + 4, 7u, 4u);
            be(p + 8, g->frames, 4u);
            be(p + 12, size, 4u);
            for (uint32_t i = 0u; i < 100u; ++i) {
                p[16u + i] = (uint8_t)((uint64_t)start[1u + g->frames * i / 100u] * 256u / size);
            }
        }
    } else if (g->index == GEN_VBRI) {
        p = out + first + 36u;
        const uint32_t entries = 50u, each = (g->frames + entries - 1u) / entries;
        memcpy(p, "VBRI", 4u);
        be(p + 4, 1u, 2u);
        be(p + 10, size, 4u);
        be(p + 14, g->frames, 4u);
        be(p + 18, entries, 2u);
        be(p + 20, 1u, 2u);
        be(p + 22, 4u, 2u);
        be(p + 24, each, 2u);
        for (uint32_t i = 0u; i < entries; ++i) {
            const uint32_t a = i * each, b = a + each;
            const uint32_t from = a < g->frames ? start[1u + a] : size, to = b < g->frames ? start[1u + b] : size;
            be(p + 26u + 4u * i, to - from, 4u);
        }
    }
    if (g->ape) {
        assert(at + 64u <= cap);
        for (uint32_t i = 0u; i < 2u; ++i) { /* header and footer, no items */
            memcpy(out + at, "APETAGEX\xD0\x07\0\0\x20", 13u);
            out[at + 23u] = i == 0u ? 0xA0u : 0x80u;
            at += 32u;
        }
    }
    if (g->id3v1) {
        assert(at + 128u <= cap);
        memcpy(out + at, "TAGname", 7u);
        at += 128u;
    }
    return at;
}
