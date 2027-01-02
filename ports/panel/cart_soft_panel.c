#include "cart_soft_panel.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Whether it was another shade before. */
static bool put(cart_soft_panel_t *p, uint32_t x, uint32_t y, uint8_t grey)
{
    uint8_t *at = p->pixels + (size_t)y * p->stride, now = grey;
    if (p->fmt == CART_PIX_L8) {
        at += x;
    } else if (p->fmt == CART_PIX_I4) {
        const uint32_t v = ((uint32_t)grey + 8u) / 17u, shift = x % 2u ? 0u : 4u;
        at += x / 2u;
        now = (uint8_t)((*at & ~(15u << shift)) | (v << shift));
    } else {
        const uint32_t bit = 0x80u >> (x % 8u);
        at += x / 8u;
        now = (uint8_t)(grey >= 128u ? *at | bit : *at & ~bit);
    }
    if (*at == now) return false;
    *at = now;
    return true;
}

uint8_t cart_soft_panel_grey(const cart_soft_panel_t *p, uint32_t x, uint32_t y)
{
    const uint8_t *row = p->pixels + (size_t)y * p->stride;
    if (p->fmt == CART_PIX_L8) return row[x];
    if (p->fmt == CART_PIX_I4) return (uint8_t)(((row[x / 2u] >> (x % 2u ? 0u : 4u)) & 15u) * 17u);
    return (row[x / 8u] >> (7u - x % 8u)) & 1u ? 255u : 0u;
}

static void flush(void *ctx, uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint8_t *grey, size_t stride,
                  bool last, cart_refresh_hint_t hint)
{
    cart_soft_panel_t *p = (cart_soft_panel_t *)ctx;
    if (x >= p->width || y >= p->height || w > p->width - x || h > p->height - y) return;
    uint32_t x0 = w, y0 = h, x1 = 0u, y1 = 0u;
    for (uint32_t j = 0u; j < h; ++j) {
        for (uint32_t i = 0u; i < w; ++i) {
            if (!put(p, x + i, y + j, grey[j * stride + i])) continue;
            if (i < x0) x0 = i;
            if (i >= x1) x1 = i + 1u;
            if (j < y0) y0 = j;
            y1 = j + 1u;
        }
    }
    if (x1 != 0u) {
        p->touched = true;
        x0 += x; x1 += x; y0 += y; y1 += y;
        const bool first = p->x0 == p->x1;
        if (first || x0 < p->x0) p->x0 = x0;
        if (first || y0 < p->y0) p->y0 = y0;
        if (first || x1 > p->x1) p->x1 = x1;
        if (first || y1 > p->y1) p->y1 = y1;
    }
    if (last) {
        if (p->touched || hint >= CART_REFRESH_QUALITY) ++p->frames;
        p->touched = false;
        p->hint = hint;
    }
}

static uint32_t stride_of(uint16_t width, cart_pixel_fmt_t fmt)
{
    return fmt == CART_PIX_I1 ? (width + 7u) / 8u : fmt == CART_PIX_I4 ? (width + 1u) / 2u : width;
}

cart_err_t cart_soft_panel_wrap(cart_soft_panel_t *p, uint16_t width, uint16_t height, cart_pixel_fmt_t fmt,
                                uint8_t *pixels, uint32_t stride)
{
    memset(p, 0, sizeof(*p));
    if (width == 0u || height == 0u || fmt < CART_PIX_I1 || fmt > CART_PIX_L8 || !pixels ||
        stride < stride_of(width, fmt)) return CART_ERR_INVALID;
    p->width = width;
    p->height = height;
    p->fmt = fmt;
    p->stride = stride;
    p->pixels = pixels;
    p->x1 = width; /* nobody has taken any of it */
    p->y1 = height;
    return CART_OK;
}

cart_err_t cart_soft_panel_init(cart_soft_panel_t *p, uint16_t width, uint16_t height, cart_pixel_fmt_t fmt)
{
    memset(p, 0, sizeof(*p));
    if (width == 0u || height == 0u || fmt < CART_PIX_I1 || fmt > CART_PIX_L8) return CART_ERR_INVALID;
    const size_t bytes = (size_t)stride_of(width, fmt) * height;
    uint8_t *pixels = (uint8_t *)malloc(bytes);
    if (!pixels) return CART_ERR_NOMEM;
    memset(pixels, 0xFF, bytes);
    return cart_soft_panel_wrap(p, width, height, fmt, pixels, stride_of(width, fmt));
}

void cart_soft_panel_deinit(cart_soft_panel_t *p)
{
    free(p->pixels);
    p->pixels = NULL;
}

cart_panel_t cart_soft_panel_interface(cart_soft_panel_t *p, uint16_t dpi, uint32_t caps)
{
    return (cart_panel_t){.ctx = p, .width = p->width, .height = p->height, .dpi = dpi, .caps = caps, .flush = flush};
}

/* ---- PNG without compression ---- */

typedef struct {
    FILE    *f;
    uint32_t crc;
    bool     bad;
} png_t;

static void out(png_t *o, const uint8_t *d, size_t n)
{
    for (size_t i = 0u; i < n; ++i) {
        o->crc ^= d[i];
        for (uint32_t b = 0u; b < 8u; ++b) o->crc = (o->crc >> 1) ^ ((o->crc & 1u) ? 0xEDB88320u : 0u);
    }
    if (fwrite(d, 1u, n, o->f) != n) o->bad = true;
}

static void out32(png_t *o, uint32_t v)
{
    const uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    out(o, b, sizeof(b));
}

static void chunk(png_t *o, uint32_t len, const char *type)
{
    out32(o, len);
    o->crc = UINT32_MAX;
    out(o, (const uint8_t *)type, 4u);
}

static void rows(const cart_soft_panel_t *p, png_t *o)
{
    uint8_t line[128];
    uint32_t a = 1u, b = 0u;
    const uint32_t n = (uint32_t)p->width + 1u; /* filter byte */
    for (uint32_t y = 0u; y < p->height; ++y) { /* one stored block per row */
        const uint8_t head[5] = {y + 1u == p->height, (uint8_t)n, (uint8_t)(n >> 8), (uint8_t)~n, (uint8_t)(~n >> 8)};
        out(o, head, sizeof(head));
        uint32_t fill = 0u;
        for (uint32_t i = 0u; i < n; ++i) {
            line[fill] = i == 0u ? 0u : cart_soft_panel_grey(p, i - 1u, y);
            a = (a + line[fill++]) % 65521u;
            b = (b + a) % 65521u;
            if (fill == sizeof(line) || i + 1u == n) {
                out(o, line, fill);
                fill = 0u;
            }
        }
    }
    out32(o, (b << 16) | a);
}

cart_err_t cart_soft_panel_save_png(const cart_soft_panel_t *p, const char *path)
{
    static const uint8_t magic[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    static const uint8_t kind[5] = {8u, 0u, 0u, 0u, 0u}; /* 8 bit grey */
    static const uint8_t zlib[2] = {0x78, 0x01};
    png_t o = {.f = fopen(path, "wb")};
    if (!o.f) return CART_ERR_IO;
    out(&o, magic, sizeof(magic));
    chunk(&o, 13u, "IHDR");
    out32(&o, p->width);
    out32(&o, p->height);
    out(&o, kind, sizeof(kind));
    out32(&o, ~o.crc);
    chunk(&o, 2u + p->height * (5u + p->width + 1u) + 4u, "IDAT");
    out(&o, zlib, sizeof(zlib));
    rows(p, &o);
    out32(&o, ~o.crc);
    chunk(&o, 0u, "IEND");
    out32(&o, ~o.crc);
    if (fclose(o.f) != 0) o.bad = true;
    return o.bad ? CART_ERR_IO : CART_OK;
}
