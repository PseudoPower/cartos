/* A spectrum or the wave of the sound, drawn past LVGL straight to the panel:
 * LVGL draws grey and only what changed, this is colour and changes all over. */
#include "ui_lvgl_priv.h"

#include <math.h>
#include <string.h>

#define SAMPLES  1024u /* a power of two */
#define BARS     24u
#define STRIP    8
#define LOW_HZ   50.0f
#define HIGH_HZ  14000.0f
#define RANGE_DB 42.0f /* from the foot of a bar to its top */
#define QUIET_DB (-66.0f) /* what is softer does not fill the picture */
#define PI_F     3.14159265f

/* The palette: the height in bright and dim, and the caps. */
#define SHADES 64
enum { INK_BACK = 0, INK_BRIGHT = 1, INK_DIM = INK_BRIGHT + SHADES, INK_CAP = INK_DIM + SHADES, INKS };

struct uil_visual {
    cart_sys_hal_t sys;
    cart_listen_t   listen;
    float          re[SAMPLES], im[SAMPLES];
    float          turn[SAMPLES / 2u]; /* cosine over half a circle */
    int16_t        pcm[SAMPLES];
    float          bar[BARS], cap[BARS]; /* 0..1 */
    float          top_db;  /* loudest of late: soft music moves as well */
    float          peak;    /* the same for the wave */
    float          wave;    /* its height, which fades away in silence */
    uint32_t       ms;      /* of the last picture */
    uint16_t       ink[INKS]; /* RGB565 */
    uint8_t        grey[INKS];
    uint32_t       width;
    uint8_t        strip[];
};

uil_visual_t *uil_visual_create(const cart_sys_hal_t *sys, const cart_listen_t *listen, uint32_t width)
{
    uil_visual_t *v = (uil_visual_t *)sys->alloc_fn(sys->ctx, sizeof(*v) + (size_t)width * STRIP);
    if (!v) return NULL;
    memset(v, 0, sizeof(*v));
    v->sys = *sys;
    v->listen = *listen;
    v->width = width;
    v->top_db = QUIET_DB;
    for (uint32_t i = 0u; i < SAMPLES / 2u; ++i) v->turn[i] = cosf(2.0f * PI_F * (float)i / (float)SAMPLES);
    return v;
}

void uil_visual_destroy(uil_visual_t *v)
{
    if (v) v->sys.free_fn(v->sys.ctx, v);
}

/* ---- From samples to bars ---- */

/* In place, radix 2, forward. */
static void transform(uil_visual_t *v)
{
    for (uint32_t i = 1u, j = 0u; i < SAMPLES; ++i) {
        uint32_t bit = SAMPLES / 2u;
        for (; (j & bit) != 0u; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i >= j) continue;
        const float re = v->re[i]; /* im is still 0 */
        v->re[i] = v->re[j];
        v->re[j] = re;
    }
    const uint32_t quarter = SAMPLES / 4u;
    for (uint32_t half = 1u; half < SAMPLES; half *= 2u) {
        const uint32_t step = SAMPLES / 2u / half;
        for (uint32_t k = 0u; k < half; ++k) {
            const uint32_t at = k * step;
            const float c = v->turn[at];
            /* Minus the sine, which is the cosine a quarter on. */
            const float ws = at < quarter ? v->turn[at + quarter] : -v->turn[at - quarter];
            for (uint32_t i = k; i < SAMPLES; i += 2u * half) {
                float *ar = &v->re[i], *ai = &v->im[i], *br = &v->re[i + half], *bi = &v->im[i + half];
                const float tr = *br * c - *bi * ws, ti = *br * ws + *bi * c;
                *br = *ar - tr;
                *bi = *ai - ti;
                *ar += tr;
                *ai += ti;
            }
        }
    }
}

static float power_at(const uil_visual_t *v, uint32_t bin) { return v->re[bin] * v->re[bin] + v->im[bin] * v->im[bin]; }

/* The loudest between two places of the spectrum. Low bars are narrower than one
 * bin and take their share of two. */
static float loudest(const uil_visual_t *v, float from, float to)
{
    if (to > (float)(SAMPLES / 2u - 2u)) to = (float)(SAMPLES / 2u - 2u);
    const uint32_t a = (uint32_t)from;
    if (to < from) return 0.0f;
    const float part = from - (float)a;
    float best = power_at(v, a) * (1.0f - part) + power_at(v, a + 1u) * part;
    for (uint32_t i = a + 1u; (float)i < to; ++i) best = fmaxf(best, power_at(v, i));
    return best;
}

static void measure_bars(uil_visual_t *v, uint32_t rate, bool sounds, float s)
{
    float db[BARS], top = QUIET_DB;
    if (sounds) {
        for (uint32_t i = 0u; i < SAMPLES; ++i) { /* Hann */
            const float c = i < SAMPLES / 2u ? v->turn[i] : -v->turn[i - SAMPLES / 2u];
            v->re[i] = (float)v->pcm[i] * (0.5f - 0.5f * c);
            v->im[i] = 0.0f;
        }
        transform(v);
        const float ratio = powf(HIGH_HZ / LOW_HZ, 1.0f / (float)BARS);
        float from = LOW_HZ * (float)SAMPLES / (float)rate;
        for (uint32_t i = 0u; i < BARS; ++i, from *= ratio) {
            /* A full sine is 0 dB. Music has less above: 2 dB more per octave. */
            const float full = 32768.0f * (float)SAMPLES / 4.0f;
            db[i] = 10.0f * log10f(loudest(v, from, from * ratio) / (full * full) + 1e-12f) + 0.68f * (float)i;
            top = fmaxf(top, db[i]);
        }
    }
    v->top_db = top > v->top_db ? top : fmaxf(top, v->top_db - 6.0f * s);
    for (uint32_t i = 0u; i < BARS; ++i) {
        const float to = sounds ? fminf(fmaxf(1.0f + (db[i] - v->top_db) / RANGE_DB, 0.0f), 1.0f) : 0.0f;
        v->bar[i] = to > v->bar[i] ? v->bar[i] + (to - v->bar[i]) * fminf(s * 25.0f, 1.0f)
                                   : fmaxf(to, v->bar[i] - 2.2f * s);
        v->cap[i] = v->bar[i] >= v->cap[i] ? v->bar[i] : fmaxf(v->bar[i], v->cap[i] - 0.45f * s);
    }
}

static uint32_t find_edge(const int16_t *pcm, uint32_t last)
{
    for (uint32_t i = 1u; i < last; ++i) {
        if (pcm[i - 1u] < 0 && pcm[i] >= 0) return i;
    }
    return 0u;
}

static void measure_wave(uil_visual_t *v, bool sounds, float s)
{
    float peak = 330.0f; /* 1 per cent */
    for (uint32_t i = 0u; i < SAMPLES && sounds; ++i) peak = fmaxf(peak, fabsf((float)v->pcm[i]));
    v->peak = peak > v->peak ? peak : fmaxf(peak, v->peak * (1.0f - fminf(s, 1.0f) * 0.7f));
    v->wave = sounds ? 1.0f : fmaxf(0.0f, v->wave - 3.0f * s);
}

/* ---- Colours ---- */

static void mix(uil_visual_t *v, uint32_t ink, float hue, float light)
{
    float rgb[3];
    for (uint32_t i = 0u; i < 3u; ++i) { /* hue 0..1, full saturation but for a little white */
        float h = hue + (i == 0u ? 0.0f : i == 1u ? 2.0f / 3.0f : 1.0f / 3.0f);
        h -= floorf(h);
        const float c = fminf(fmaxf(fabsf(h * 6.0f - 3.0f) - 1.0f, 0.0f), 1.0f);
        rgb[i] = (0.12f + 0.88f * c) * light;
    }
    v->ink[ink] = (uint16_t)((uint32_t)(rgb[0] * 31.0f) << 11 | (uint32_t)(rgb[1] * 63.0f) << 5 |
                             (uint32_t)(rgb[2] * 31.0f));
    /* Without colour the height has to show in the grey. */
    v->grey[ink] = (uint8_t)(light * 255.0f);
}

/* From turquoise at the foot over blue and violet to orange, slowly going round. */
static void colours(uil_visual_t *v, uint32_t ms)
{
    const float drift = (float)(ms % 60000u) / 60000.0f;
    for (uint32_t i = 0u; i < SHADES; ++i) {
        const float up = (float)i / (float)(SHADES - 1);
        const float hue = 0.47f + 0.58f * up + drift;
        mix(v, INK_BRIGHT + i, hue, 0.70f + 0.30f * up);
        mix(v, INK_DIM + i, hue, 0.26f);
    }
    v->ink[INK_BACK] = 0u;
    v->grey[INK_BACK] = 0u;
    v->ink[INK_CAP] = 0xFFFFu;
    v->grey[INK_CAP] = 255u;
}

/* ---- Drawing ---- */

/* One row, y from the top of the picture. */
static void bars_row(const uil_visual_t *v, uint8_t *out, int32_t y, int32_t w, int32_t h)
{
    const int32_t foot = h * 5 / 6;      /* below it the reflection */
    const int32_t pitch = w / (int32_t)BARS, left = (w - pitch * (int32_t)BARS + 2) / 2;
    const int32_t up = y < foot ? foot - 1 - y : (y - foot) * 3; /* above the foot */
    if (y == foot) return;
    for (uint32_t i = 0u; i < BARS; ++i) {
        const int32_t tall = 1 + (int32_t)(v->bar[i] * (float)(foot - 3));
        const int32_t cap = 2 + (int32_t)(v->cap[i] * (float)(foot - 4));
        uint8_t ink = INK_BACK;
        if (up < tall) ink = (uint8_t)((y < foot ? INK_BRIGHT : INK_DIM) + up * (SHADES - 1) / foot);
        else if (y < foot && (up == cap || up == cap - 1) && v->cap[i] > 0.02f) ink = INK_CAP;
        if (ink != INK_BACK) memset(out + left + (int32_t)i * pitch, ink, (size_t)(pitch - 2));
    }
}

/* Where the wave is at x, as a row. */
static int32_t wave_at(const uil_visual_t *v, uint32_t edge, int32_t x, int32_t w, int32_t h)
{
    const uint32_t i = edge + (uint32_t)x * (SAMPLES / 2u) / (uint32_t)w;
    const float a = (float)v->pcm[i] / (v->peak * 1.08f) * v->wave;
    return h / 2 - (int32_t)lrintf(a * (float)(h / 2 - 3));
}

static void wave_strip(const uil_visual_t *v, uint8_t *out, int32_t y0, int32_t rows, int32_t w, int32_t h,
                       uint32_t edge)
{
    int32_t before = wave_at(v, edge, 0, w, h);
    for (int32_t x = 0; x < w; ++x) {
        const int32_t at = wave_at(v, edge, x, w, h);
        const int32_t a = LV_MIN(before, at) - 1, b = LV_MAX(before, at) + 1;
        const uint8_t shade = (uint8_t)(x * (SHADES - 1) / w);
        for (int32_t y = 0; y < rows; ++y) {
            const int32_t row = y0 + y;
            if (row >= a && row <= b) out[y * w + x] = (uint8_t)(INK_BRIGHT + shade);
            else if (row >= a - 2 && row <= b + 2) out[y * w + x] = (uint8_t)(INK_DIM + shade); /* glow */
        }
        before = at;
    }
}

static void send(uil_visual_t *v, const cart_panel_t *p, int32_t x, int32_t y, int32_t w, int32_t rows, bool last)
{
    if (p->blit) {
        p->blit(p->ctx, (uint16_t)x, (uint16_t)y, (uint16_t)w, (uint16_t)rows, v->strip, (size_t)w, v->ink, last);
        return;
    }
    for (int32_t i = 0; i < w * rows; ++i) v->strip[i] = v->grey[v->strip[i]];
    p->flush(p->ctx, (uint16_t)x, (uint16_t)y, (uint16_t)w, (uint16_t)rows, v->strip, (size_t)w, last,
             CART_REFRESH_FAST);
}

bool uil_visual_draw(uil_visual_t *v, const cart_panel_t *p, const lv_area_t *at, uint32_t style, uint32_t ms,
                     bool stale)
{
    const int32_t w = lv_area_get_width(at), h = lv_area_get_height(at);
    if (w < (int32_t)BARS * 3 || h < 16 || w > (int32_t)v->width || at->x1 < 0 || at->y1 < 0 || at->x2 >= p->width ||
        at->y2 >= p->height) {
        return false;
    }
    uint32_t rate = 0u;
    const bool sounds = v->listen.read(v->listen.ctx, v->pcm, SAMPLES, &rate) && rate != 0u;
    bool moving = sounds || v->wave > 0.0f;
    for (uint32_t i = 0u; i < BARS; ++i) moving = moving || v->cap[i] > 0.0f;
    if (!moving && !stale) return false;
    const uint32_t since = ms - v->ms;
    const float s = (float)(since < 200u ? since : 200u) / 1000.0f;
    v->ms = ms;
    /* Without sound the last samples fade, so they must still be there. */
    measure_bars(v, rate, sounds && style == 0u, s);
    measure_wave(v, sounds, s);
    if (!sounds && v->wave == 0.0f) memset(v->pcm, 0, sizeof(v->pcm));
    colours(v, ms);
    const uint32_t edge = find_edge(v->pcm, SAMPLES / 2u);
    for (int32_t y = 0; y < h; y += STRIP) {
        const int32_t rows = LV_MIN(h - y, STRIP);
        memset(v->strip, INK_BACK, (size_t)(w * rows));
        if (style == 0u) {
            for (int32_t j = 0; j < rows; ++j) bars_row(v, v->strip + j * w, y + j, w, h);
        } else {
            wave_strip(v, v->strip, y, rows, w, h, edge);
        }
        send(v, p, at->x1, at->y1 + y, w, rows, y + rows == h);
    }
    return true;
}
