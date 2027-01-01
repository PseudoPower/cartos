#include "mp3.h"

#include "mp3_dec.h"

#include <string.h>

#define FRAME_MAX   1441u                   /* bytes: 320 kbit/s at 32 kHz */
#define LOW_WATER   4096u                   /* read more below this */
#define TWO_FRAMES  (2u * FRAME_MAX + 4u)   /* what it takes to recognise one */
#define FOUR_FRAMES (4u * FRAME_MAX + 4u)
#define SEARCH_MAX  (256u * 1024u)
#define TAGS_MAX    8u
#define FRAME_MIN   24u                     /* bytes: 8 kbit/s at 24 kHz */
#define SKIPS_MAX   16u                     /* per call, so the caller stays in control */

typedef struct {
    uint32_t rate, kbps, bytes;
    uint16_t channels, samples;
    uint16_t side; /* from the frame to where a Xing header would be, without CRC */
    bool     crc;
} head_t;

static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8u | p[1]; }
static uint32_t be32(const uint8_t *p) { return be16(p) << 16u | be16(p + 2); }
static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8u | (uint32_t)p[2] << 16u | (uint32_t)p[3] << 24u;
}

static bool parse(const uint8_t *p, head_t *h)
{
    static const uint16_t kbps1[] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
    static const uint16_t kbps2[] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
    static const uint16_t hz[] = {44100, 48000, 32000};
    const uint32_t version = p[1] >> 3u & 3u, layer = p[1] >> 1u & 3u; /* 3 = MPEG 1, 2 = 2, 0 = 2.5 */
    const uint32_t rate = p[2] >> 4u, freq = p[2] >> 2u & 3u;
    if (p[0] != 0xFFu || p[1] < 0xE0u || version == 1u || layer != 1u || rate == 0u || rate == 15u ||
        freq == 3u || (p[3] & 3u) == 2u) {
        return false;
    }
    const bool one = version == 3u, mono = p[3] >> 6u == 3u;
    h->rate = (uint32_t)hz[freq] >> (one ? 0u : version == 2u ? 1u : 2u);
    h->kbps = one ? kbps1[rate] : kbps2[rate];
    h->samples = one ? 1152u : 576u;
    h->bytes = h->samples / 8u * h->kbps * 1000u / h->rate + (p[2] >> 1u & 1u);
    h->channels = mono ? 1u : 2u;
    h->side = one ? (mono ? 21u : 36u) : (mono ? 13u : 21u);
    h->crc = (p[1] & 1u) == 0u;
    return true;
}

/* A frame is believed when others like it follow, as far as we can see. */
static bool believable(const uint8_t *p, size_t len, bool last, head_t *first)
{
    if (len < 4u || !parse(p, first)) return false;
    size_t at = first->bytes;
    for (uint32_t k = 0u; k < 3u; ++k) {
        if (at + 4u > len) return k != 0u || (last && at == len);
        head_t h;
        if (!parse(p + at, &h) || h.rate != first->rate) return false;
        at += h.bytes;
    }
    return true;
}

static cart_err_t refill(mp3_t *m, const cart_file_api_t *files, void *file, uint8_t *in, uint32_t below)
{
    const uint32_t left = m->len - m->pos;
    if (left >= below || m->file_at >= m->end) return CART_OK;
    memmove(in, in + m->pos, left);
    m->pos = 0u;
    m->len = left;
    uint64_t n = m->end - m->file_at;
    if (n > MP3_IN_BYTES - left) n = MP3_IN_BYTES - left;
    const cart_err_t err = files->read_at(files->ctx, file, m->file_at, in + left, (size_t)n);
    if (err != CART_OK) return err;
    m->file_at += n;
    m->len += (uint32_t)n;
    return CART_OK;
}

static void jump(mp3_t *m, uint64_t at)
{
    m->file_at = at;
    m->pos = m->len = 0u;
}

/* ID3v2 in front, possibly with a picture of megabytes. ID3v1 and APE behind. */
static cart_err_t skip_tags(mp3_t *m, const cart_file_api_t *files, void *file, uint64_t size)
{
    uint8_t b[32];
    m->data = 0u;
    m->end = size;
    for (uint32_t i = 0u; i < TAGS_MAX && m->end - m->data >= 10u; ++i) {
        const cart_err_t err = files->read_at(files->ctx, file, m->data, b, 10u);
        if (err != CART_OK) return err;
        if (memcmp(b, "ID3", 3u) != 0) break;
        const uint64_t n = ((uint32_t)(b[6] & 0x7Fu) << 21u | (uint32_t)(b[7] & 0x7Fu) << 14u |
                            (uint32_t)(b[8] & 0x7Fu) << 7u | (b[9] & 0x7Fu)) +
                           ((b[5] & 0x10u) != 0u ? 20u : 10u);
        if (n >= m->end - m->data) return CART_ERR_FAULT;
        m->data += n;
    }
    if (m->end - m->data >= 128u) {
        const cart_err_t err = files->read_at(files->ctx, file, m->end - 128u, b, 3u);
        if (err != CART_OK) return err;
        if (memcmp(b, "TAG", 3u) == 0) m->end -= 128u;
    }
    if (m->end - m->data >= 32u) {
        const cart_err_t err = files->read_at(files->ctx, file, m->end - 32u, b, 32u);
        if (err != CART_OK) return err;
        const uint64_t n = (uint64_t)le32(b + 12) + ((b[23] & 0x80u) != 0u ? 32u : 0u);
        if (memcmp(b, "APETAGEX", 8u) == 0 && n <= m->end - m->data) m->end -= n;
    }
    return CART_OK;
}

/* Leaves the first frame at in[m->pos] with as much behind it as fits. */
static cart_err_t find_first(mp3_t *m, const cart_file_api_t *files, void *file, uint8_t *in, head_t *h)
{
    jump(m, m->data);
    for (uint32_t searched = 0u; searched < SEARCH_MAX;) {
        cart_err_t err = refill(m, files, file, in, MP3_IN_BYTES);
        if (err != CART_OK) return err;
        const bool last = m->file_at >= m->end;
        const uint32_t stop = last ? m->len : m->len - FOUR_FRAMES;
        for (; m->pos < stop; ++m->pos, ++searched) {
            if (!believable(in + m->pos, m->len - m->pos, last, h)) continue;
            m->data = m->file_at - (m->len - m->pos);
            return refill(m, files, file, in, MP3_IN_BYTES);
        }
        if (last) break;
    }
    return CART_ERR_FAULT;
}

/* VBRI: p holds n bytes of a table of how many bytes each stretch of `each`
 * frames takes. The last entries may lie beyond the end. */
static void table_to_toc(mp3_t *m, const uint8_t *p, size_t n, uint64_t frames)
{
    const uint32_t count = be16(p), scale = be16(p + 2), width = be16(p + 4), each = be16(p + 6);
    uint64_t sum = 0u, total = 0u;
    p += 8;
    n -= 8u;
    if (width == 0u || width > 4u || count == 0u || count > n / width || each == 0u || frames == 0u) return;
    for (uint32_t pass = 0u; pass < 2u; ++pass) {
        uint32_t percent = 0u;
        sum = 0u;
        for (uint32_t i = 0u; i < count; ++i) {
            for (; pass == 1u && percent < 100u && percent * frames <= (uint64_t)i * each * 100u; ++percent) {
                m->toc[percent] = (uint8_t)(sum * 256u / (total + 1u));
            }
            uint32_t v = 0u;
            for (uint32_t k = 0u; k < width; ++k) v = v << 8u | p[i * width + k];
            sum += (uint64_t)v * scale;
        }
        for (; pass == 1u && percent < 100u; ++percent) m->toc[percent] = (uint8_t)(sum * 256u / (total + 1u));
        total = sum;
    }
    m->toc_bytes = total;
    m->has_toc = total != 0u;
}

/* The first frame may be silence that carries the length. True if it does;
 * *count stays 0 if the header leaves the number of frames out. */
static bool read_index(mp3_t *m, const uint8_t *p, const head_t *h, uint32_t *count)
{
    m->toc_from = m->data;
    for (uint32_t extra = 0u; extra <= (h->crc ? 2u : 0u); extra += 2u) {
        size_t at = (size_t)h->side + extra;
        if (at + 8u > h->bytes || (memcmp(p + at, "Xing", 4u) != 0 && memcmp(p + at, "Info", 4u) != 0)) continue;
        const uint32_t flags = be32(p + at + 4u);
        const size_t need = ((flags & 1u) != 0u ? 4u : 0u) + ((flags & 2u) != 0u ? 4u : 0u) +
                            ((flags & 4u) != 0u ? 100u : 0u);
        at += 8u;
        if (at + need > h->bytes) return true;
        if ((flags & 1u) != 0u) {
            *count = be32(p + at);
            at += 4u;
        }
        m->toc_bytes = m->end - m->data;
        if ((flags & 2u) != 0u) {
            if (be32(p + at) != 0u) m->toc_bytes = be32(p + at);
            at += 4u;
        }
        if ((flags & 4u) != 0u) {
            memcpy(m->toc, p + at, 100u);
            m->has_toc = true;
        }
        return true;
    }
    if (h->bytes < 62u || memcmp(p + 36, "VBRI", 4u) != 0) return false;
    *count = be32(p + 50);
    table_to_toc(m, p + 54, h->bytes - 54u, *count);
    return true;
}

static uint32_t estimate(const mp3_t *m, const uint8_t *in)
{
    uint64_t kbps = 0u, n = 0u;
    head_t h;
    for (uint32_t at = m->pos; at + 4u <= m->len && parse(in + at, &h) && h.rate == m->rate; at += h.bytes) {
        kbps += h.kbps;
        ++n;
    }
    if (n == 0u) return 1u;
    const uint64_t frames = (m->end - m->data) * 8u * m->rate * n / (kbps * 1000u);
    return frames == 0u ? 1u : frames > UINT32_MAX ? UINT32_MAX : (uint32_t)frames;
}

cart_err_t mp3_open(mp3_t *m, const cart_file_api_t *files, void *file, uint64_t size, uint8_t *in, void *state)
{
    memset(m, 0, sizeof(*m));
    head_t h;
    cart_err_t err = skip_tags(m, files, file, size);
    if (err == CART_OK) err = find_first(m, files, file, in, &h);
    if (err != CART_OK) return err;
    m->rate = h.rate;
    m->channels = h.channels;
    m->frame_samples = h.samples;
    uint32_t count = 0u;
    if (m->len - m->pos >= h.bytes && read_index(m, in + m->pos, &h, &count)) {
        m->pos += h.bytes;
        m->data += h.bytes;
        if (m->data >= m->end) return CART_ERR_FAULT;
    }
    const uint64_t frames = (uint64_t)count * h.samples;
    const bool sane = count != 0u && count <= (m->end - m->data) / FRAME_MIN + 1u && frames <= UINT32_MAX;
    m->frames = sane ? (uint32_t)frames : estimate(m, in);
    mp3_dec_reset(state);
    return CART_OK;
}

/* A frame unlike the others is played the way the output was opened. */
static void fit_channels(const mp3_t *m, int16_t *out, size_t n, uint16_t channels)
{
    if (channels == m->channels) return;
    if (m->channels == 1u) {
        for (size_t i = 0u; i < n; ++i) out[i] = (int16_t)(((int32_t)out[2u * i] + out[2u * i + 1u]) / 2);
    } else {
        for (size_t i = n; i-- > 0u;) out[2u * i] = out[2u * i + 1u] = out[i];
    }
}

/* Puts m->pos at the next frame like the others, searching after a jump or damage.
 * False when this buffer has none left; what may be half of one is kept. */
static bool line_up(mp3_t *m, const uint8_t *in, head_t *h)
{
    const bool last = m->file_at >= m->end;
    if (!m->lost && m->len - m->pos >= 4u && parse(in + m->pos, h) && h->rate == m->rate) {
        if (h->bytes <= m->len - m->pos) return true;
        m->pos = m->len; /* cut off by the end of the file: the buffer holds more than a frame before it */
        return false;
    }
    m->lost = true;
    const uint32_t stop = last ? m->len : m->len - TWO_FRAMES;
    for (; m->pos < stop; ++m->pos) {
        const uint32_t left = m->len - m->pos;
        if (!believable(in + m->pos, left, last, h) || h->rate != m->rate || h->bytes > left) continue;
        m->lost = false;
        return true;
    }
    return false;
}

cart_err_t mp3_read(mp3_t *m, const cart_file_api_t *files, void *file, uint8_t *in, void *state,
                    int16_t *out, size_t *n, bool *end)
{
    *n = 0u;
    *end = false;
    for (uint32_t i = 0u; i < SKIPS_MAX; ++i) {
        const cart_err_t err = refill(m, files, file, in, LOW_WATER);
        if (err != CART_OK) return err;
        if (m->len == m->pos) {
            *end = true;
            return CART_OK;
        }
        head_t h;
        if (!line_up(m, in, &h)) continue;
        /* Given just the one frame, the decoder does not search by itself: its
         * search takes some sound data for a header without a bit rate. */
        mp3_dec_info_t f;
        const size_t got = mp3_dec_frame(state, in + m->pos, h.bytes, out, &f);
        m->pos += h.bytes;
        if (got == 0u || f.rate != m->rate) { /* keeps its time */
            memset(out, 0, (size_t)m->frame_samples * m->channels * sizeof(*out));
            *n = m->frame_samples;
        } else {
            fit_channels(m, out, got, f.channels);
            *n = got;
        }
        return CART_OK;
    }
    return CART_OK;
}

void mp3_seek(mp3_t *m, uint32_t at, void *state)
{
    uint64_t to = m->end;
    if (at < m->frames) {
        if (m->has_toc) {
            const uint64_t x = (uint64_t)at * 100000u / m->frames; /* 1/1000 of a percent */
            const uint32_t i = (uint32_t)(x / 1000u);
            const uint32_t a = m->toc[i], b = i < 99u ? m->toc[i + 1u] : 256u;
            const uint64_t part = a * 1000u + (b > a ? (b - a) * (x % 1000u) : 0u);
            to = m->toc_from + m->toc_bytes * part / 256000u;
        } else {
            to = m->data + (uint64_t)((double)(m->end - m->data) * at / m->frames);
        }
        if (to < m->data) to = m->data;
        if (to > m->end) to = m->end;
    }
    jump(m, to);
    m->lost = true;
    mp3_dec_reset(state);
}
