/* T23 and the exit conditions of M3 on the whole desktop host: what is charged
 * to whom, what survives a change of applications, 100 of them without a trace,
 * and a reader that runs out of memory at every possible point. */
#include "nap.h"
#include "cart_sim_pcm.h"
#include "epub_gen.h"
#include "ref_apps.h"
#include "desk.h"
#ifdef MIXED_DIR
#include "app_rogue.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#undef NDEBUG
#include <assert.h>

#define UI_BYTES  CART_UI_LVGL_APP_BYTES
#define WIDTH  680u
#define HEIGHT 1212u
#define PAGE_BYTES (WIDTH / 2u * HEIGHT)

static uint64_t       now_us;
static cart_sim_pcm_t pcm;
static desk_t        *d;
static bool           threads;
static bool           small;
static const char    *library = LIBRARY_DIR;

static uint64_t virtual_now(void *ctx) { (void)ctx; return now_us; }

static uint64_t real_now(void *ctx)
{
    (void)ctx;
    static cart_posix_hal_t clock; /* only its clock is used */
    return cart_posix_hal_interface(&clock).now_us(&clock);
}

static const char *font(void)
{
    static const char *const known[] = {
        "/System/Library/Fonts/Hiragino Sans GB.ttc", "/System/Library/Fonts/STHeiti Medium.ttc",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
        "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
    };
    for (size_t i = 0u; i < sizeof(known) / sizeof(known[0]); ++i) {
        if (access(known[i], R_OK) == 0) return known[i];
    }
    return NULL;
}

static void boot_device(bool with_threads, const char *carts)
{
    threads = with_threads;
    cart_sim_pcm_init(&pcm, threads ? real_now : virtual_now, NULL);
    const desk_cfg_t cfg = {
        .carts_dir = carts,
        .apps = &cart_ref_apps, .home = "launcher", .library = library, .font = font(), .width = WIDTH,
        .untouched = strcmp(library, LIBRARY_DIR) == 0, /* other tests use it too */
        .height = HEIGHT, .dpi = 300u, .fmt = CART_PIX_I4, .pcm = cart_sim_pcm_interface(&pcm),
        .threads = threads, .small = small, .now_us = threads ? NULL : virtual_now
    };
    d = desk_create(&cfg);
    assert(d);
#ifdef MIXED_DIR
    if (carts) {
        /* The existing VM fault fixture binds probe at startup. */
        static const cart_service_t probe = {.name = "probe", .version = 1u};
        assert(cart_register_service(d->host, &probe, NULL) == CART_OK);
    }
#endif
    assert(desk_start(d, "launcher", NULL) == CART_OK);
}

static void boot(bool with_threads) { boot_device(with_threads, NULL); }

/* Everything that happens without time passing, or for real a little of it. */
static void settle(void)
{
    uint32_t quiet = 0u;
    for (uint32_t i = 0u; i < 20000u; ++i) {
        quiet = desk_step(d) != 0u && !mod_ibreader_busy(d->reader) ? quiet + 1u : 0u;
        if (quiet == (threads ? 3u : 1u)) return;
        if (threads) nap_us(200);
        else now_us += 10u;
    }
    assert(false && "never at rest");
}

static void pass(uint32_t ms)
{
    for (const uint64_t end = now_us + ms * 1000u; now_us < end; now_us += 5000u) settle();
}

static void tap(const char *text)
{
    int32_t x = 0, y = 0;
    if (!cart_ui_lvgl_find(d->ui, text, &x, &y)) {
        (void)fprintf(stderr, "%s not on the screen of %s\n", text, desk_foreground(d));
        assert(false);
    }
    cart_ui_lvgl_pointer(d->ui, x, y, true);
    cart_ui_lvgl_pointer(d->ui, x, y, false);
    settle();
}

static void key(uint32_t k) { desk_key(d, k); settle(); }
static bool sees(const char *text) { return cart_ui_lvgl_find(d->ui, text, NULL, NULL); }
static bool front(const char *id) { return strcmp(desk_foreground(d), id) == 0; }

static void open_book(void)
{
    tap("阅读");
    assert(front("inkbook_reader"));
    tap("book");
}

static cart_mem_stats_t mem(void)
{
    cart_mem_stats_t s;
    assert(cart_mem_snapshot(cart_host_memory(d->host), &s) == CART_OK);
    return s;
}

static uint32_t total(const cart_mem_usage_t *u) { return u->reserved_bytes + u->committed_bytes; }

/* Allocations by part. The glyph cache fills up as texts appear, so it is only
 * bounded, by the bytes charged to the system. */
typedef struct {
    unsigned part[DESK_SYS_COUNT];
} live_t;

static live_t live(void)
{
    live_t l;
    for (uint32_t i = 0u; i < DESK_SYS_COUNT; ++i) l.part[i] = atomic_load(&d->sys[i].live);
    return l;
}

static void same_allocs(const live_t *before, const char *when, uint32_t n)
{
    const live_t l = live();
    bool same = true;
    for (uint32_t i = 0u; i < DESK_SYS_COUNT; ++i) {
        if (i != DESK_SYS_FONT && l.part[i] != before->part[i]) same = false;
    }
    if (same) return;
    (void)fprintf(stderr, "%s %u: host %u reader %u audio %u, before %u %u %u (font %u, %u)\n", when, n, l.part[0],
                  l.part[2], l.part[3], before->part[0], before->part[2], before->part[3], l.part[1], before->part[1]);
    assert(false);
}

static uint32_t font_bytes(void)
{
    const cart_font_cfg_t cfg = {.data = d->font_data, .size = d->font_size, .cache_bytes = 1024u * 1024u};
    return d->font ? (uint32_t)cart_font_footprint(&cfg) : 0u;
}

static void test_shared_resources(void)
{
    boot(false);
    settle();
    cart_mem_stats_t m = mem();
    assert(total(&m.active) == UI_BYTES && total(&m.system) == font_bytes() && total(&m.background) == 0u);

    tap("音乐");
    tap("播放");
    pass(1000u);
    m = mem();
    assert(total(&m.active) == UI_BYTES + MOD_FILES_BYTES && total(&m.background) == MOD_AUDIO_BYTES);

    /* A page belongs to the reader, the interface and the screen, yet is charged
     * once: one on show and one prepared, whatever is turned. */
    key(DESK_KEY_HOME);
    open_book();
    m = mem();
    const uint32_t reading = total(&m.active);
    const uint32_t pages = reading - UI_BYTES - MOD_FILES_BYTES - 3072u * 1024u;
    assert(pages >= 2u * PAGE_BYTES && pages < 2u * PAGE_BYTES + 8192u);
    assert(total(&m.app_pool) == reading);
    for (uint32_t i = 0u; i < 20u; ++i) {
        key(CART_KEY_NEXT);
        m = mem();
        assert(total(&m.active) == reading && total(&m.app_pool) == reading);
    }
    assert(m.app_pool.peak_bytes <= reading + PAGE_BYTES + 65536u);

    /* Gone with the application: everything private. Kept: font and music. */
    key(CART_KEY_BACK);
    assert(front("inkbook_reader") && sees("当前"));
    m = mem();
    assert(total(&m.app_pool) == UI_BYTES + MOD_FILES_BYTES);
    key(CART_KEY_BACK);
    assert(front("launcher"));
    m = mem();
    assert(total(&m.app_pool) == UI_BYTES && total(&m.system) == font_bytes() &&
           total(&m.background) == MOD_AUDIO_BYTES);
    assert(atomic_load(&pcm.gaps) == 0u);
    tap("音乐");
    tap("停止");
    m = mem();
    assert(total(&m.background) == 0u);
    assert(desk_destroy(d));
}

/* The reader's own heap fails for a while at every allocation in turn. There is
 * no other heap to fall back on, see tools/check_heap.sh. */
static void test_reader_out_of_memory(void)
{
    boot(false);
    settle();
    for (uint32_t i = 0u; i < 2u; ++i) { /* LVGL keeps some things from the first time */
        open_book();
        key(DESK_KEY_HOME);
    }
    uint32_t failures = 0u, good = 0u;
    const live_t before = live();
    for (uint32_t at = 0u; good < 3u; ++at) {
        assert(at < 200u);
        atomic_store(&d->sys[DESK_SYS_READER].pass, at);
        atomic_store(&d->sys[DESK_SYS_READER].fail, 1000u);
        open_book();
        for (uint32_t i = 0u; i < 3u; ++i) key(CART_KEY_NEXT);
        if (sees("无法打开")) {
            assert(sees("内存不足"));
            ++failures;
        }
        good = atomic_load(&d->sys[DESK_SYS_READER].pass) != 0u ? good + 1u : 0u; /* not reached any more */
        atomic_store(&d->sys[DESK_SYS_READER].pass, 0u);
        atomic_store(&d->sys[DESK_SYS_READER].fail, 0u);
        key(DESK_KEY_HOME);
        assert(front("launcher"));
        const cart_mem_stats_t m = mem();
        assert(total(&m.app_pool) == UI_BYTES);
        same_allocs(&before, "failing from", at);
    }
    assert(failures != 0u);
    assert(desk_destroy(d));
}

/* Desktop, book, desktop, music and round again, 100 changes in all. */
static void test_hundred_switches(bool with_threads)
{
    boot(with_threads);
    settle();
    tap("音乐");
    tap("播放");
    for (uint32_t i = 0u; threads && atomic_load(&pcm.frames) == 0u; ++i) {
        assert(i < 5000u);
        nap_us(1000);
    }
    key(DESK_KEY_HOME);
    live_t allocs = {{0}};
    cart_mem_stats_t first = {0};
    for (uint32_t i = 0u; i < 26u; ++i) {
        tap(i % 2u ? "音乐" : "阅读");
        assert(front(i % 2u ? "music" : "inkbook_reader"));
        if (i % 2u == 0u) tap("book");
        for (uint32_t k = 0u; k < i % 5u; ++k) key(CART_KEY_NEXT);
        if (i % 6u == 0u) key(CART_KEY_BACK); /* to the list */
        key(i % 3u ? DESK_KEY_HOME : CART_KEY_BACK);
        assert(front("launcher"));
        /* And straight from one to the other. */
        assert(cart_host_request_switch(d->host, "inkbook_reader", NULL, 0u) == CART_OK);
        settle();
        assert(front("inkbook_reader"));
        tap("book");
        key(DESK_KEY_HOME);
        if (!threads) pass(200u);
        const cart_mem_stats_t m = mem();
        if (i == 1u) { /* both have run */
            allocs = live();
            first = m;
        } else if (i > 1u) {
            same_allocs(&allocs, "round", i);
            assert(total(&m.app_pool) == total(&first.app_pool) && total(&m.system) == total(&first.system) &&
                   total(&m.background) == total(&first.background));
        }
    }
    cart_audio_state_t s;
    assert(desk_audio(d, &s) && s.status == CART_AUDIO_PLAYING);
    assert(atomic_load(&pcm.gaps) == 0u && atomic_load(&pcm.frames) != 0u);
    assert(desk_destroy(d));
}

/* Pages until nothing changes any more. */
static uint32_t turn_all(uint32_t k)
{
    for (uint32_t n = 0u;; ++n) {
        const uint32_t frames = d->panel.frames;
        key(k);
        assert(front("inkbook_reader") && !sees("内存不足") && n < 1000u);
        if (d->panel.frames == frames) return n;
    }
}

/* A computer has room to spare. The same book within what a reading device gets. */
static void test_small_device(void)
{
    small = true;
    boot(false);
    settle();
    tap("音乐"); /* no sound here, so the desktop explains */
    assert(front("launcher"));
    tap("知道了");
    open_book();
    assert(!sees("无法打开"));
    const uint32_t there = turn_all(CART_KEY_NEXT), back = turn_all(CART_KEY_PREV);
    assert(there > 50u && there == back);
    const cart_mem_stats_t m = mem();
    assert(m.app_pool.peak_bytes <= cart_profile_reader.memory.app_pool_bytes);
    key(CART_KEY_BACK);
    key(CART_KEY_BACK);
    assert(front("launcher"));
    assert(desk_destroy(d));
    small = false;
}

#ifdef MIXED_DIR
static void start_music(bool with_threads)
{
    boot_device(with_threads, MIXED_DIR);
    settle();
    tap("音乐");
    tap("播放");
    if (threads) {
        for (uint32_t i = 0u; atomic_load(&pcm.frames) == 0u; ++i) {
            assert(i < 5000u);
            nap_us(1000u);
        }
    } else pass(500u);
    key(DESK_KEY_HOME);
    assert(front("launcher") && sees("星砂") && sees("rogue"));
}

static void check_recovery(const live_t *baseline, const cart_mem_stats_t *first, uint32_t round)
{
    assert(front("launcher") && sees("星砂") && d->stop == CART_STOP_NONE);
    assert(!d->vm_runner.vm.rw && cart_loader_live(&d->cart_loader) == 0u);
    assert(mod_timer_tick(d->timer) == UINT32_MAX);
    const cart_mem_stats_t m = mem();
    assert(total(&m.app_pool) == total(&first->app_pool) && total(&m.system) == total(&first->system) &&
           total(&m.background) == total(&first->background));
    same_allocs(baseline, "cartridge", round);
    cart_audio_state_t audio;
    assert(desk_audio(d, &audio) && audio.status == CART_AUDIO_PLAYING);
    assert(atomic_load(&pcm.gaps) == 0u && atomic_load(&pcm.frames) != 0u);
}

static void test_mixed(void)
{
    start_music(false);
    tap("星砂");
    key(CART_KEY_BACK);
    const live_t before = live();
    const cart_mem_stats_t first = mem();
    for (uint32_t i = 0u; i < 50u; ++i) {
        tap("星砂");
        assert(front("starsand") && d->vm_runner.vm.rw && sees("分数"));
        key(CART_KEY_SELECT);
        key(i % 2u ? DESK_KEY_HOME : CART_KEY_BACK);
        pass(100u);
        check_recovery(&before, &first, i);
    }
    assert(desk_destroy(d));
}

static void test_faults(void)
{
    start_music(true);
    const live_t before = live();
    const cart_mem_stats_t first = mem();
    static const uint32_t faults[] = {ROGUE_WRITE_OUT, ROGUE_LOOP};
    for (size_t i = 0; i < 2u; ++i) {
        tap("rogue");
        assert(front("rogue") && d->vm_runner.vm.rw);
        const uint64_t start = real_now(NULL);
        desk_key(d, faults[i]);
        /* As in the window loop, run the next VM slice without sleeping. */
        while (!front("launcher") || !sees("星砂")) {
            (void)desk_step(d);
            assert(d->stop == CART_STOP_NONE && real_now(NULL) - start < 5000000u);
        }
        const uint64_t elapsed = real_now(NULL) - start;
        (void)fprintf(stderr, "%s to desktop in %llu us\n", i ? "loop" : "write", (unsigned long long)elapsed);
#if !CARTOS_SANITIZED
        assert(elapsed < 500000u);
#endif
        check_recovery(&before, &first, faults[i]);
    }
    assert(desk_destroy(d));
}
#endif

/* ---- A book that is converted first ---- */

static void make_epub(const char *path, const gen_epub_t *g)
{
    static uint8_t buf[GEN_EPUB_MAX];
    const size_t size = gen_epub(g, buf);
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(buf, 1u, size, f) == size && fclose(f) == 0);
}

/* On with the conversion until this is on the screen. */
static void convert(const char *text)
{
    for (uint32_t i = 0u; !sees(text); ++i) {
        assert(i < 50u);
        mod_ibreader_hold(d->reader, false);
        (void)mod_ibreader_work(d->reader);
        mod_ibreader_hold(d->reader, true);
        settle();
    }
}

static void picture(const char *name)
{
    const char *dir = getenv("CARTOS_SHOTS");
    static char path[512];
    if (!dir) return;
    (void)snprintf(path, sizeof(path), "%s/%s.png", dir, name);
    assert(cart_soft_panel_save_png(&d->panel, path) == CART_OK);
}

static void test_converted_books(void)
{
    static char dir[64], path[96];
    strcpy(dir, "/tmp/cartos-books.XXXXXX");
    assert(mkdtemp(dir));
    library = dir;
    const char *const name[] = {"one.epub", "two.epub", "three.epub"};
    for (uint32_t i = 0u; i < 3u; ++i) {
        (void)snprintf(path, sizeof(path), "%s/%s", dir, name[i]);
        make_epub(path, &(gen_epub_t){.broken = i == 1u, .ncx = i == 2u});
    }
    boot(false);
    settle();

    /* All of it, and then the first page comes by itself. */
    tap("阅读");
    mod_ibreader_hold(d->reader, true);
    tap("one");
    assert(sees("第一次打开，正在转换") && sees("已转换 0 / 6 章"));
    picture("converting");
    tap("马上阅读"); /* there is nothing to read yet */
    assert(sees("正在转换"));
    mod_ibreader_hold(d->reader, false);
    settle();
    assert(!sees("正在转换") && !sees("马上阅读"));
    key(CART_KEY_BACK);

    /* The second time there is nothing to wait for. */
    mod_ibreader_hold(d->reader, true);
    tap("one");
    assert(!sees("正在转换"));
    key(CART_KEY_BACK);

    /* Begun at once; what comes later is converted when somebody goes there. */
    tap("two");
    convert("已转换 1 / 6 章");
    picture("begin");
    tap("马上阅读");
    assert(!sees("正在转换") && !sees("马上阅读"));
    picture("reading");
    key(CART_KEY_MENU);
    tap("目录");
    tap("Section 50");
    settle();
    assert(!sees("正在准备"));
    mod_ibreader_hold(d->reader, false);
    settle();

    /* It opens where it was left, also after a start of the device. */
    const size_t size = (size_t)d->panel.stride * d->panel.height;
    uint8_t *const was = (uint8_t *)malloc(size);
    assert(was);
    memcpy(was, d->panel.pixels, size);
    for (uint32_t i = 0u; i < 2u; ++i) {
        key(CART_KEY_BACK);
        assert(memcmp(was, d->panel.pixels, size) != 0);
        if (i == 1u) {
            key(CART_KEY_BACK);
            assert(desk_destroy(d));
            boot(false);
            settle();
            tap("阅读");
        }
        tap("two");
        settle();
        assert(memcmp(was, d->panel.pixels, size) == 0);
    }
    free(was);
    key(CART_KEY_BACK);

    /* Left half way, it goes on from there. */
    mod_ibreader_hold(d->reader, true);
    tap("three");
    convert("已转换 3 / 6 章"); /* a screen this slow does not show every step */
    key(CART_KEY_BACK);
    assert(sees("three") && !sees("正在转换"));
    tap("three");
    assert(!sees("正在转换")); /* what it starts with is there */
    mod_ibreader_hold(d->reader, false);
    settle();
    key(CART_KEY_BACK);
    key(CART_KEY_BACK);
    assert(front("launcher") && desk_destroy(d));
    library = LIBRARY_DIR;
    (void)snprintf(path, sizeof(path), "rm -r %s", dir);
    assert(system(path) == 0);
}

int main(void)
{
    test_converted_books();
#ifdef MIXED_DIR
    test_faults();
    test_mixed();
#endif
    test_shared_resources();
    test_reader_out_of_memory();
    test_small_device();
    test_hundred_switches(false);
    test_hundred_switches(true);
    return 0;
}
