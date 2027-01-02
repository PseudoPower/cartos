#include "rdr_inflate.h"
#include "rdr_priv.h"

#include <limits.h>
#include <string.h>

/* stb_image has no allocator context, so the budget of the decode under way
 * sits here. */
static _Thread_local rdr_budget_t *current;

static void *image_resize(void *p, size_t old, size_t n)
{
    void *q = rdr_budget_alloc(current, n);
    if (q && p) {
        memcpy(q, p, old < n ? old : n);
        rdr_budget_free(current, p);
    }
    return q;
}

#define STBI_MALLOC(n)                 rdr_budget_alloc(current, (n))
#define STBI_REALLOC_SIZED(p, old, n)  image_resize((p), (old), (n))
#define STBI_FREE(p)                   rdr_budget_free(current, (p))
#define STBI_NO_STDIO
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_GIF /* or GCC misses a function that is only declared */
#define STBI_NO_FAILURE_STRINGS
#define STBI_ASSERT(x)      ((void)0)
#define STBI_MAX_DIMENSIONS 8192
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* ---- Made to fit ----
 * Lines come in from the top and are averaged down to the size the page shows,
 * so that the picture is never in memory as large as it is in the book. */

typedef struct {
    uint32_t  in_w, in_h, w, h;
    uint32_t  y;    /* lines taken */
    uint32_t *sum;  /* of the line of the result under way, 8 more bits each */
    uint32_t *line; /* one line in, averaged across */
    uint8_t  *out;
} fit_t;

static void fit_size(fit_t *f, uint32_t w, uint32_t h, uint32_t want_w, uint32_t want_h)
{
    f->in_w = w;
    f->in_h = h;
    f->w = want_w != 0u && want_w < w ? want_w : w;
    f->h = want_h != 0u && want_h < h ? want_h : h;
}

static bool fit_open(fit_t *f, rdr_budget_t *budget)
{
    const size_t n = (size_t)f->w * f->h;
    f->sum = (uint32_t *)rdr_budget_alloc(budget, 2u * f->w * sizeof(*f->sum));
    f->out = (uint8_t *)rdr_budget_alloc(budget, n);
    if (!f->sum || !f->out) return false;
    f->line = f->sum + f->w;
    memset(f->sum, 0, f->w * sizeof(*f->sum));
    memset(f->out, 0xFF, n); /* what never comes stays paper */
    return true;
}

/* Keeps the result when it goes to *out. */
static void fit_close(fit_t *f, rdr_budget_t *budget, rd_bitmap_t *out)
{
    rdr_budget_free(budget, f->sum);
    if (!out) {
        rdr_budget_free(budget, f->out);
        return;
    }
    *out = (rd_bitmap_t){
        .pixels = f->out, .width = (uint16_t)f->w, .height = (uint16_t)f->h, .stride = (uint16_t)f->w
    };
}

/* A dot of the result is in_w wide and one of the picture w, so one of the
 * picture touches two at most. The same goes for lines. */
static void fit_line(fit_t *f, const uint8_t *grey)
{
    if (f->y >= f->in_h) return;
    uint32_t to = 0u, room = f->in_w, sum = 0u;
    for (uint32_t x = 0u; x < f->in_w; ++x) {
        const uint32_t part = room < f->w ? room : f->w;
        sum += grey[x] * part;
        room -= part;
        if (room == 0u) {
            f->line[to++] = (uint32_t)(((uint64_t)sum << 8) / f->in_w);
            sum = grey[x] * (f->w - part);
            room = f->in_w - (f->w - part);
        }
    }
    const uint32_t row = (uint32_t)((uint64_t)f->y * f->h / f->in_h);
    const uint32_t left = (uint32_t)((uint64_t)(row + 1u) * f->in_h - (uint64_t)f->y * f->h);
    const uint32_t part = left < f->h ? left : f->h;
    ++f->y;
    for (uint32_t x = 0u; x < f->w; ++x) f->sum[x] += f->line[x] * part;
    if (part != left) return;
    uint8_t *px = f->out + (size_t)row * f->w;
    for (uint32_t x = 0u; x < f->w; ++x) {
        px[x] = (uint8_t)((f->sum[x] / f->in_h + 128u) >> 8);
        f->sum[x] = f->line[x] * (f->h - part);
    }
}

/* ---- JPEG ----
 * stb_image keeps all planes of the whole picture, some 10 MB for a cover. Of
 * the usual kind, with brightness in a plane of its own, only that one is kept
 * here, a row of blocks at a time. A progressive one comes in several passes over
 * the whole picture and is kept as its coefficients; if there is no room for
 * those, as the mean of each block, which is coarse but better than nothing. */

typedef struct {
    stbi__context s;
    stbi__jpeg    j;
    fit_t         fit;
    uint32_t      wide; /* of the band */
    uint8_t      *band; /* one row of blocks */
    short        *coeff; /* progressive */
    uint32_t      kept;  /* of 64 to a block, or 1 */
    STBI__SIMD_ALIGN(short, data[64]);
} jpeg_t;

static void put_block(jpeg_t *d, uint32_t bx, uint32_t by)
{
    d->j.idct_block_kernel(d->band + (size_t)by * 8u * d->wide + bx * 8u, (int)d->wide, d->data);
}

static void put_band(jpeg_t *d, uint32_t rows)
{
    for (uint32_t y = 0u; y < rows; ++y) fit_line(&d->fit, d->band + (size_t)y * d->wide);
    memset(d->band, 0xFF, (size_t)rows * d->wide);
}

static bool jpeg_block(jpeg_t *d, int n, uint32_t x, uint32_t y)
{
    stbi__jpeg *j = &d->j;
    stbi__huffman *dc = j->huff_dc + j->img_comp[n].hd;
    const int ha = j->img_comp[n].ha;
    if (!d->coeff) {
        return stbi__jpeg_decode_block(j, d->data, dc, j->huff_ac + ha, j->fast_ac[ha], n,
                                       j->dequant[j->img_comp[n].tq]) != 0;
    }
    short *at = n == 0 ? d->coeff + ((size_t)y * (d->wide / 8u) + x) * d->kept : d->data;
    if (j->nomore && j->scan_n == 1) return true;
    if (j->spec_start == 0) return stbi__jpeg_decode_block_prog_dc(j, at, dc, n) != 0;
    return stbi__jpeg_decode_block_prog_ac(j, at, j->huff_ac + ha, j->fast_ac[ha]) != 0;
}

/* After each unit: false when the data ends here. */
static bool jpeg_go_on(stbi__jpeg *j)
{
    if (--j->todo > 0) return true;
    if (j->code_bits < 24) stbi__grow_buffer_unsafe(j);
    if (!STBI__RESTART(j->marker)) return false;
    stbi__jpeg_reset(j);
    return true;
}

/* To the next marker: nothing in this pass is needed. */
static bool jpeg_skip(jpeg_t *d)
{
    do {
        d->j.marker = stbi__skip_jpeg_junk_at_end(&d->j);
    } while (STBI__RESTART(d->j.marker));
    return true;
}

/* False for damaged data; what was read until then stays. */
static bool jpeg_scan(jpeg_t *d)
{
    stbi__jpeg *j = &d->j;
    stbi__jpeg_reset(j);
    const bool one = j->scan_n == 1;
    const int first = j->order[0];
    if (one && (first != 0 || (d->coeff && d->kept == 1u && j->spec_start != 0))) return jpeg_skip(d);
    const uint32_t across = (uint32_t)(one ? (j->img_comp[first].x + 7) / 8 : j->img_mcu_x);
    const uint32_t down = (uint32_t)(one ? (j->img_comp[first].y + 7) / 8 : j->img_mcu_y);
    for (uint32_t y = 0u; y < down; ++y) {
        bool good = true, more = true, seen = false;
        for (uint32_t x = 0u; x < across && good && more; ++x) {
            for (int k = 0; k < j->scan_n && good; ++k) {
                const int n = j->order[k];
                const uint32_t bw = one ? 1u : (uint32_t)j->img_comp[n].h, bh = one ? 1u : (uint32_t)j->img_comp[n].v;
                for (uint32_t i = 0u; i < bw * bh && good; ++i) {
                    good = jpeg_block(d, n, x * bw + i % bw, y * bh + i / bw);
                    if (good && n == 0 && !d->coeff) put_block(d, x * bw + i % bw, i / bw);
                }
                seen |= n == 0;
            }
            more = good && jpeg_go_on(j);
        }
        if (seen && !d->coeff) put_band(d, one ? 8u : (uint32_t)j->img_comp[0].v * 8u);
        if (!good) return false;
        if (!more) return true;
    }
    return true;
}

/* All passes of a progressive one are in. */
static void jpeg_finish(jpeg_t *d)
{
    const stbi__uint16 *scale = d->j.dequant[d->j.img_comp[0].tq];
    const uint32_t across = d->wide / 8u;
    const short *at = d->coeff;
    for (uint32_t y = 0u; y * 8u < d->fit.in_h; ++y) {
        for (uint32_t x = 0u; x < across; ++x, at += d->kept) {
            for (uint32_t i = 0u; i < 64u; ++i) d->data[i] = (short)(i < d->kept ? at[i] * scale[i] : 0);
            put_block(d, x, 0u);
        }
        put_band(d, 8u);
    }
}

/* False for the kinds left to stb_image. */
static bool jpeg_plan(jpeg_t *d, uint32_t want_w, uint32_t want_h)
{
    stbi__jpeg *j = &d->j;
    const int parts = d->s.img_n;
    int h_max = 1, v_max = 1;
    if ((parts != 1 && parts != 3) || j->rgb == 3 || (parts == 3 && j->app14_color_transform == 0)) {
        return false;
    }
    for (int i = 0; i < parts; ++i) {
        if (j->img_comp[i].h > h_max) h_max = j->img_comp[i].h;
        if (j->img_comp[i].v > v_max) v_max = j->img_comp[i].v;
    }
    if (j->img_comp[0].h != h_max || j->img_comp[0].v != v_max) return false;
    const int w = (int)d->s.img_x, h = (int)d->s.img_y;
    j->img_mcu_x = (w + h_max * 8 - 1) / (h_max * 8);
    j->img_mcu_y = (h + v_max * 8 - 1) / (v_max * 8);
    for (int i = 0; i < parts; ++i) {
        j->img_comp[i].x = (w * j->img_comp[i].h + h_max - 1) / h_max;
        j->img_comp[i].y = (h * j->img_comp[i].v + v_max - 1) / v_max;
    }
    fit_size(&d->fit, (uint32_t)w, (uint32_t)h, want_w, want_h);
    d->wide = (uint32_t)(j->img_mcu_x * h_max * 8);
    return true;
}

static bool jpeg_pixels(jpeg_t *d)
{
    stbi__jpeg *j = &d->j;
    uint32_t passes = 0u;
    int m = stbi__get_marker(j);
    while (!stbi__EOI(m) && !stbi__at_eof(&d->s) && passes < 100u && (d->coeff || d->fit.y == 0u)) {
        if (stbi__SOS(m)) {
            if (!stbi__process_scan_header(j)) break;
            ++passes;
            if (!jpeg_scan(d)) break;
            if (j->marker == STBI__MARKER_none) j->marker = stbi__skip_jpeg_junk_at_end(j);
        } else if (!stbi__process_marker(j, m)) {
            break;
        }
        m = stbi__get_marker(j);
        if (STBI__RESTART(m)) m = stbi__get_marker(j);
    }
    if (d->coeff && passes != 0u) jpeg_finish(d);
    return passes != 0u;
}

static bool jpeg_room(jpeg_t *d, rdr_budget_t *budget)
{
    const size_t rows = (size_t)d->j.img_comp[0].v * 8u, n = d->wide * rows;
    d->band = (uint8_t *)rdr_budget_alloc(budget, n);
    if (!d->band || !fit_open(&d->fit, budget)) return false;
    memset(d->band, 0xFF, n);
    if (!d->j.progressive) return true;
    const size_t blocks = (size_t)d->wide / 8u * ((size_t)d->j.img_mcu_y * rows / 8u);
    d->kept = 64u;
    d->coeff = (short *)rdr_budget_alloc(budget, blocks * 64u * sizeof(short));
    if (!d->coeff) {
        d->kept = 1u;
        d->coeff = (short *)rdr_budget_alloc(budget, blocks * sizeof(short));
    }
    if (d->coeff) memset(d->coeff, 0, blocks * d->kept * sizeof(short));
    return d->coeff != NULL;
}

static ikb_err_t decode_jpeg(rdr_budget_t *budget, const uint8_t *blob, size_t len, uint32_t want_w, uint32_t want_h,
                             rd_bitmap_t *out)
{
    jpeg_t *d = (jpeg_t *)rdr_budget_alloc(budget, sizeof(*d));
    if (!d) return IKB_ERR_NOMEM;
    memset(d, 0, sizeof(*d));
    stbi__start_mem(&d->s, blob, (int)len);
    d->j.s = &d->s;
    stbi__setup_jpeg(&d->j);
    ikb_err_t err = IKB_ERR_UNSUPPORTED;
    if (stbi__decode_jpeg_header(&d->j, STBI__SCAN_header) && jpeg_plan(d, want_w, want_h)) {
        err = jpeg_room(d, budget) ? IKB_OK : IKB_ERR_NOMEM;
        if (err == IKB_OK && !jpeg_pixels(d)) err = IKB_ERR_FORMAT;
        rdr_budget_free(budget, d->coeff);
        rdr_budget_free(budget, d->band);
        fit_close(&d->fit, budget, err == IKB_OK ? out : NULL);
    }
    rdr_budget_free(budget, d);
    return err;
}

/* ---- PNG ----
 * Row by row, for the same reason. */

typedef struct {
    tinfl_decompressor inflate;
    uint8_t            window[TINFL_LZ_DICT_SIZE];
    uint8_t            shade[256], clear[256]; /* of a palette */
    uint32_t           w, h, bits, kind, channels, line; /* bytes of a line */
    uint32_t           x, y; /* next byte of the line, 0 is its filter */
    uint8_t            filter;
    uint8_t           *row, *above, *grey;
    fit_t              fit;
} png_t;

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint32_t grey_of(const uint8_t *rgb) { return (77u * rgb[0] + 150u * rgb[1] + 29u * rgb[2] + 128u) >> 8; }

static uint32_t png_dot(const png_t *d, uint32_t x)
{
    const uint8_t *p = d->row;
    uint32_t v, alpha = 255u;
    if (d->bits < 8u) {
        const uint32_t per = 8u / d->bits, max = (1u << d->bits) - 1u;
        v = (uint32_t)p[x / per] >> (8u - d->bits - x % per * d->bits) & max;
        if (d->kind != 3u) v = v * 255u / max;
    } else {
        const uint32_t size = d->bits / 8u;
        p += (size_t)x * d->channels * size;
        const uint8_t rgb[3] = {p[0], d->channels > 2u ? p[size] : 0u, d->channels > 2u ? p[2u * size] : 0u};
        v = d->channels > 2u ? grey_of(rgb) : p[0];
        if ((d->kind & 4u) != 0u) alpha = p[(d->channels - 1u) * size];
    }
    if (d->kind == 3u) {
        alpha = d->clear[v];
        v = d->shade[v];
    }
    return (v * alpha + 255u * (255u - alpha) + 127u) / 255u;
}

static void png_unfilter(png_t *d)
{
    const uint32_t back = (d->channels * d->bits + 7u) / 8u;
    for (uint32_t i = 0u; i < d->line; ++i) {
        const int a = i >= back ? d->row[i - back] : 0, b = d->above[i], c = i >= back ? d->above[i - back] : 0;
        int add = 0;
        if (d->filter == 1u) add = a;
        else if (d->filter == 2u) add = b;
        else if (d->filter == 3u) add = (a + b) / 2;
        else if (d->filter == 4u) {
            const int pa = b > c ? b - c : c - b, pb = a > c ? a - c : c - a;
            const int e = a + b - 2 * c, pc = e < 0 ? -e : e;
            add = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
        }
        d->row[i] = (uint8_t)(d->row[i] + add);
    }
}

static void png_line(png_t *d)
{
    png_unfilter(d);
    for (uint32_t x = 0u; x < d->w; ++x) d->grey[x] = (uint8_t)png_dot(d, x);
    fit_line(&d->fit, d->grey);
    uint8_t *swap = d->above;
    d->above = d->row;
    d->row = swap;
    ++d->y;
    d->x = 0u;
}

static void png_bytes(png_t *d, const uint8_t *p, size_t n)
{
    while (n != 0u && d->y < d->h) {
        if (d->x == 0u) {
            d->filter = *p++;
            --n;
            d->x = 1u;
            continue;
        }
        size_t part = d->line + 1u - d->x;
        if (part > n) part = n;
        memcpy(d->row + d->x - 1u, p, part);
        d->x += (uint32_t)part;
        p += part;
        n -= part;
        if (d->x == d->line + 1u) png_line(d);
    }
}

/* One IDAT after the other; the data goes on across them. */
static void png_data(png_t *d, const uint8_t *p, size_t len, size_t *fill, tinfl_status *status)
{
    size_t at = 0u;
    while (*status > TINFL_STATUS_DONE && d->y < d->h) {
        size_t in = len - at, got = TINFL_LZ_DICT_SIZE - *fill;
        *status = tinfl_decompress(&d->inflate, p + at, &in, d->window, d->window + *fill, &got,
                                   TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_HAS_MORE_INPUT);
        at += in;
        png_bytes(d, d->window + *fill, got);
        *fill = (*fill + got) & (TINFL_LZ_DICT_SIZE - 1u);
        if (*status == TINFL_STATUS_NEEDS_MORE_INPUT && at == len) return;
    }
}

/* False for what stb_image should look at: interlaced, or strange. */
static bool png_plan(png_t *d, const uint8_t *b, size_t len, uint32_t want_w, uint32_t want_h)
{
    static const uint8_t channels[7] = {1, 0, 3, 1, 2, 0, 4};
    if (len < 33u || memcmp(b + 12, "IHDR", 4u) != 0) return false;
    d->w = be32(b + 16);
    d->h = be32(b + 20);
    d->bits = b[24];
    d->kind = b[25];
    if (d->w == 0u || d->h == 0u || d->w > STBI_MAX_DIMENSIONS || d->h > STBI_MAX_DIMENSIONS || d->kind > 6u ||
        b[28] != 0u) {
        return false;
    }
    d->channels = channels[d->kind];
    const bool small = d->bits == 1u || d->bits == 2u || d->bits == 4u;
    if (d->channels == 0u || !(d->bits == 8u || (d->bits == 16u && d->kind != 3u) || (small && d->channels == 1u))) return false;
    d->line = (d->w * d->channels * d->bits + 7u) / 8u;
    fit_size(&d->fit, d->w, d->h, want_w, want_h);
    return true;
}

static void png_chunks(png_t *d, const uint8_t *b, size_t len)
{
    tinfl_status status = TINFL_STATUS_NEEDS_MORE_INPUT;
    size_t fill = 0u;
    tinfl_init(&d->inflate);
    memset(d->clear, 0xFF, sizeof(d->clear));
    for (size_t at = 8u; len - at >= 12u;) {
        const uint8_t *p = b + at + 8u;
        const size_t left = len - at - 12u;
        const size_t n = be32(b + at) < left ? be32(b + at) : left;
        if (memcmp(p - 4, "PLTE", 4u) == 0) {
            for (size_t i = 0u; i < 256u && 3u * i + 2u < n; ++i) d->shade[i] = (uint8_t)grey_of(p + 3u * i);
        } else if (memcmp(p - 4, "tRNS", 4u) == 0 && d->kind == 3u) {
            memcpy(d->clear, p, n < 256u ? n : 256u);
        } else if (memcmp(p - 4, "IDAT", 4u) == 0) {
            png_data(d, p, n, &fill, &status);
        } else if (memcmp(p - 4, "IEND", 4u) == 0) {
            return;
        }
        at += 12u + n;
    }
}

static ikb_err_t decode_png(rdr_budget_t *budget, const uint8_t *blob, size_t len, uint32_t want_w, uint32_t want_h,
                            rd_bitmap_t *out)
{
    png_t *d = (png_t *)rdr_budget_alloc(budget, sizeof(*d));
    if (!d) return IKB_ERR_NOMEM;
    memset(d, 0, sizeof(*d));
    ikb_err_t err = IKB_ERR_UNSUPPORTED;
    uint8_t *lines = NULL;
    if (png_plan(d, blob, len, want_w, want_h)) {
        const size_t n = 2u * (size_t)d->line + d->w;
        lines = (uint8_t *)rdr_budget_alloc(budget, n);
        err = fit_open(&d->fit, budget) && lines ? IKB_OK : IKB_ERR_NOMEM;
        if (err == IKB_OK) {
            memset(lines, 0, n);
            d->row = lines;
            d->above = lines + d->line;
            d->grey = d->above + d->line;
            png_chunks(d, blob, len);
            if (d->y == 0u) err = IKB_ERR_FORMAT;
        }
        fit_close(&d->fit, budget, err == IKB_OK ? out : NULL);
    }
    rdr_budget_free(budget, lines);
    rdr_budget_free(budget, d);
    return err;
}

/* ---- */

/* Grey over white paper, packed in place. */
static ikb_err_t decode_rest(rdr_budget_t *budget, const uint8_t *blob, size_t len, bool clear, rd_bitmap_t *out)
{
    int w = 0, h = 0, channels = 0;
    current = budget;
    uint8_t *px = stbi_load_from_memory(blob, (int)len, &w, &h, &channels, clear ? 2 : 1);
    current = NULL;
    if (!px) return IKB_ERR_FORMAT;
    const size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0u; clear && i < n; ++i) {
        const uint32_t grey = px[2u * i], alpha = px[2u * i + 1u];
        px[i] = (uint8_t)((grey * alpha + 255u * (255u - alpha) + 127u) / 255u);
    }
    *out = (rd_bitmap_t){.pixels = px, .width = (uint16_t)w, .height = (uint16_t)h, .stride = (uint16_t)w};
    return IKB_OK;
}

static ikb_err_t decode(void *ctx, const ikb_image_info_t *info, const uint8_t *blob, size_t len,
                        uint16_t want_w, uint16_t want_h, rd_bitmap_t *out)
{
    (void)info; /* may be wrong about the kind */
    rdr_budget_t *budget = (rdr_budget_t *)ctx;
    if (!blob || len < 8u || len > INT_MAX) return IKB_ERR_FORMAT;
    const bool jpeg = blob[0] == 0xFFu && blob[1] == 0xD8u, png = memcmp(blob, "\x89PNG\r\n\x1a\n", 8u) == 0;
    const ikb_err_t err = jpeg ? decode_jpeg(budget, blob, len, want_w, want_h, out)
                        : png ? decode_png(budget, blob, len, want_w, want_h, out) : IKB_ERR_UNSUPPORTED;
    return err == IKB_ERR_UNSUPPORTED ? decode_rest(budget, blob, len, !jpeg, out) : err;
}

static void release(void *ctx, rd_bitmap_t *bmp)
{
    rdr_budget_free(ctx, bmp->pixels);
    bmp->pixels = NULL;
}

rd_image_decoder_t rdr_image_decoder(rdr_budget_t *budget)
{
    return (rd_image_decoder_t){.decode = decode, .release = release, .ctx = budget};
}
