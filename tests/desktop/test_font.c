/* Shared font: real glyphs, a bounded cache, and use from several threads.
 * Needs a CJK font file; without one only the error paths run. */
#include "cart_font.h"
#include "cart_posix.h"

#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#undef NDEBUG
#include <assert.h>

static const char *const candidates[] = {
    "/System/Library/Fonts/Hiragino Sans GB.ttc", "/System/Library/Fonts/STHeiti Medium.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
    "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc"
};

typedef union { size_t size; max_align_t align; } head_t;
static size_t live, peak; /* under the font's own lock, or before and after the threads */
static bool   refuse;

static void *counted_alloc(void *ctx, size_t size)
{
    (void)ctx;
    head_t *h = refuse ? NULL : (head_t *)malloc(sizeof(*h) + size);
    if (!h) return NULL;
    h->size = size;
    live += size;
    if (live > peak) peak = live;
    return h + 1;
}

static void counted_free(void *ctx, void *p)
{
    (void)ctx;
    if (!p) return;
    head_t *h = (head_t *)p - 1;
    live -= h->size;
    free(h);
}

static void *hammer(void *arg)
{
    static const uint16_t sizes[] = {16u, 24u, 40u};
    uint8_t *bmp = (uint8_t *)malloc(64u * 64u);
    assert(bmp);
    for (uint32_t i = 0u; i < 600u; ++i) {
        cart_glyph_t g;
        assert(cart_font_glyph((cart_font_t *)arg, sizes[i % 3u], 0x4E00u + i % 100u, &g, bmp, 64u * 64u) ==
               cart_font_glyph((cart_font_t *)arg, sizes[i % 3u], 0x4E00u + i % 100u, &g, NULL, 0u));
    }
    free(bmp);
    return NULL;
}

static void test_glyphs(cart_font_t *f, const cart_font_cfg_t *cfg)
{
    cart_font_metrics_t m;
    cart_font_metrics(f, 32u, &m);
    assert(m.ascent > 20 && m.descent > 0 && m.line_height >= m.ascent + m.descent - 1);

    static uint8_t a[128 * 128], b[128 * 128];
    cart_glyph_t g;
    assert(cart_font_glyph(f, 32u, 0x4E2Du, &g, a, sizeof(a)) && g.advance >= 30 && g.advance <= 34);
    uint32_t ink = 0u;
    for (uint32_t i = 0u; i < (uint32_t)g.width * g.height; ++i) ink += a[i] > 128u;
    assert(ink > 50u && ink < (uint32_t)g.width * g.height / 2u);
    assert(cart_font_glyph(f, 32u, 0x4E2Du, &g, b, sizeof(b)) && memcmp(a, b, (size_t)g.width * g.height) == 0);
    assert(!cart_font_glyph(f, 32u, 0x4E2Du, &g, b, 10u)); /* too small a buffer */
    assert(cart_font_glyph(f, 32u, ' ', &g, b, 0u) && g.width == 0u && g.advance > 0);
    assert(!cart_font_glyph(f, 32u, 0x10FFFEu, &g, NULL, 0u));
    assert(!cart_font_glyph(f, 32u, UINT32_MAX, &g, NULL, 0u));

    refuse = true; /* no cache memory: still drawn */
    assert(cart_font_glyph(f, 32u, 0x6587u, &g, b, sizeof(b)));
    refuse = false;
    static uint8_t c[sizeof(b)];
    assert(cart_font_glyph(f, 32u, 0x6587u, &g, c, sizeof(c)) && memcmp(b, c, (size_t)g.width * g.height) == 0);

    pthread_t t[4];
    for (uint32_t i = 0u; i < 4u; ++i) assert(pthread_create(&t[i], NULL, hammer, f) == 0);
    for (uint32_t i = 0u; i < 4u; ++i) assert(pthread_join(t[i], NULL) == 0);
    assert(peak <= cart_font_footprint(cfg));
}

static const uint8_t *map_file(const char *const *names, size_t count, size_t *size)
{
    for (size_t i = 0u; i < count; ++i) {
        const int fd = open(names[i], O_RDONLY);
        struct stat st;
        if (fd < 0) continue;
        assert(fstat(fd, &st) == 0);
        void *map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        assert(map != MAP_FAILED && close(fd) == 0);
        *size = (size_t)st.st_size;
        return (const uint8_t *)map;
    }
    return NULL;
}

/* What the first file lacks comes from the second, all else from the first. */
static void test_second_file(const cart_sys_hal_t *sys)
{
    static const char *const latin[] = {
        "/System/Library/Fonts/Monaco.ttf", "/System/Library/Fonts/Geneva.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
    };
    static uint8_t a[64 * 64], b[64 * 64];
    cart_font_cfg_t cfg = {.cache_bytes = 16u * 1024u}, more = cfg;
    cart_font_t *one = NULL, *two = NULL, *cjk = NULL;
    cart_glyph_t g, h;
    int16_t w = 0;
    cfg.data = map_file(latin, sizeof(latin) / sizeof(latin[0]), &cfg.size);
    more.data = map_file(candidates, sizeof(candidates) / sizeof(candidates[0]), &more.size);
    if (!cfg.data || !more.data) {
        (void)puts("no two font files here, second file skipped");
        return;
    }
    assert(cart_font_create(sys, &cfg, &one) == CART_OK && cart_font_create(sys, &more, &cjk) == CART_OK);
    cfg.more = more.data;
    cfg.more_size = 4u;
    assert(cart_font_create(sys, &cfg, &two) == CART_ERR_INVALID && !two);
    cfg.more_size = more.size;
    assert(cart_font_create(sys, &cfg, &two) == CART_OK);
    assert(!cart_font_glyph(one, 32u, 0x4E2Du, &g, NULL, 0u));
    for (uint32_t i = 0u; i < 2u; ++i) { /* drawn, then kept */
        assert(cart_font_glyph(two, 32u, 0x4E2Du, &g, a, sizeof(a)) && cart_font_glyph(cjk, 32u, 0x4E2Du, &h, b, sizeof(b)));
        assert(g.width == h.width && g.top == h.top && memcmp(a, b, (size_t)g.width * g.height) == 0);
        assert(cart_font_glyph(two, 32u, 'R', &g, a, sizeof(a)) && cart_font_glyph(one, 32u, 'R', &h, b, sizeof(b)));
        assert(g.width == h.width && g.top == h.top && memcmp(a, b, (size_t)g.width * g.height) == 0);
    }
    assert(cart_font_advance(two, 32u, 0x4E2Du, &w) && w == cart_font_glyph(cjk, 32u, 0x4E2Du, &h, NULL, 0u) * h.advance);
    assert(!cart_font_glyph(two, 32u, 0x10FFFEu, &g, NULL, 0u));
    cart_font_destroy(one);
    cart_font_destroy(two);
    cart_font_destroy(cjk);
    assert(munmap((void *)(uintptr_t)more.data, more.size) == 0 && munmap((void *)(uintptr_t)cfg.data, cfg.size) == 0);
}

static bool test_installed(const cart_sys_hal_t *counted)
{
    bool tested = false;
    cart_font_t *f = NULL;
    for (size_t i = 0u; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        const int fd = open(candidates[i], O_RDONLY);
        struct stat st;
        if (fd < 0) continue;
        assert(fstat(fd, &st) == 0);
        void *map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        assert(map != MAP_FAILED && close(fd) == 0);
        const cart_font_cfg_t cfg = {.data = (const uint8_t *)map, .size = (size_t)st.st_size, .cache_bytes = 16u * 1024u};
        assert(cart_font_create(counted, &cfg, &f) == CART_OK);
        peak = live;
        test_glyphs(f, &cfg);
        cart_font_destroy(f);
        assert(live == 0u && munmap(map, (size_t)st.st_size) == 0);
        tested = true;
    }
    return tested;
}

int main(void)
{
    cart_posix_hal_t hal;
    assert(cart_posix_hal_init(&hal, NULL, NULL) == CART_OK);
    cart_sys_hal_t counted = cart_posix_hal_interface(&hal);
    counted.alloc_fn = counted_alloc;
    counted.free_fn = counted_free;

    static const uint8_t junk[64] = "not a font";
    cart_font_t *f = NULL;
    assert(cart_font_create(&counted, &(cart_font_cfg_t){.data = junk, .size = sizeof(junk), .cache_bytes = 1024u}, &f) == CART_ERR_INVALID);
    refuse = true;
    assert(cart_font_create(&counted, &(cart_font_cfg_t){.data = junk, .size = sizeof(junk), .cache_bytes = 1024u}, &f) == CART_ERR_NOMEM);
    refuse = false;
    assert(live == 0u && !f);

    if (!test_installed(&counted)) (void)puts("no CJK font file here, glyph checks skipped");
    test_second_file(&counted);
    assert(live == 0u);
    cart_posix_hal_deinit(&hal);
    return 0;
}
