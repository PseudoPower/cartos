#include "desk.h"

#include "mod_catalog.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define KIB(n) ((uint32_t)(n) * 1024u)
#define FONT_CACHE  KIB(1024)
#define BOOK_BYTES  KIB(3072) /* 6 MiB in the profile: this and two pages */
#define SMALL_BOOK_BYTES KIB(1024) /* 2 MiB */

/* ---- System: counted heap, one clock, a lock per part ---- */

/* Counts down. False at zero. */
static bool take_one(atomic_uint *n)
{
    unsigned left = atomic_load(n);
    while (left != 0u) {
        if (atomic_compare_exchange_weak(n, &left, left - 1u)) return true;
    }
    return false;
}

static void *sys_alloc(void *ctx, size_t size)
{
    desk_sys_t *s = (desk_sys_t *)ctx;
    desk_t *d = s->desk;
    if (d->cfg.max_alloc != 0u && size > d->cfg.max_alloc) return NULL;
    if (!take_one(&s->pass) && take_one(&s->fail)) return NULL;
    void *p = malloc(size != 0u ? size : 1u);
    if (p) atomic_fetch_add(&s->live, 1u);
    return p;
}

static void sys_free(void *ctx, void *p)
{
    if (p) atomic_fetch_sub(&((desk_sys_t *)ctx)->live, 1u);
    free(p);
}

static uint64_t sys_now(void *ctx)
{
    desk_sys_t *s = (desk_sys_t *)ctx;
    if (s->desk->cfg.now_us) return s->desk->cfg.now_us(s->desk->cfg.ctx);
    const cart_sys_hal_t hal = cart_posix_hal_interface(&s->posix);
    return hal.now_us(hal.ctx);
}

static void sys_lock(void *ctx)
{
    const cart_sys_hal_t hal = cart_posix_hal_interface(&((desk_sys_t *)ctx)->posix);
    hal.lock_fn(hal.ctx);
}

static void sys_unlock(void *ctx)
{
    const cart_sys_hal_t hal = cart_posix_hal_interface(&((desk_sys_t *)ctx)->posix);
    hal.unlock_fn(hal.ctx);
}

static void sys_wake(void *ctx)
{
    desk_t *d = ((desk_sys_t *)ctx)->desk;
    atomic_store(&d->woken, true);
    if (d->cfg.wake) d->cfg.wake(d->cfg.ctx);
}

static cart_sys_hal_t sys_of(desk_t *d, uint32_t part)
{
    return (cart_sys_hal_t){
        .ctx = &d->sys[part], .alloc_fn = sys_alloc, .free_fn = sys_free, .now_us = sys_now,
        .lock_fn = sys_lock, .unlock_fn = sys_unlock, .wake_host_fn = sys_wake
    };
}

static void poke_audio(void *ctx) { atomic_store(&((desk_t *)ctx)->audio_poked, true); }

static void log_line(void *ctx, const char *app_id, int level, const char *msg, size_t len)
{
    (void)ctx;
    static const char *const names[] = {"error", "warning", "info", "debug"};
    (void)fprintf(stderr, "%s: %s: %.*s\n", app_id,
                  names[level >= 1 && level <= 4 ? level - 1 : 3], (int)len, msg);
}

/* ---- Start ---- */

static bool complain(const char *what, cart_err_t err)
{
    (void)fprintf(stderr, "cartos-host: %s (error %d)\n", what, (int)err);
    return false;
}

static uint32_t font_cache(const desk_t *d) { return d->cfg.small ? FONT_CACHE / 2u : FONT_CACHE; }

static bool map_font(desk_t *d)
{
    if (!d->cfg.font) return true;
    const int fd = open(d->cfg.font, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        (void)fprintf(stderr, "cartos-host: cannot read font %s\n", d->cfg.font);
        if (fd >= 0) (void)close(fd);
        return false;
    }
    void *p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    (void)close(fd);
    if (p == MAP_FAILED) return complain("cannot map the font", CART_ERR_IO);
    d->font_data = (const uint8_t *)p;
    d->font_size = (size_t)st.st_size;
    const cart_sys_hal_t sys = sys_of(d, DESK_SYS_FONT);
    const cart_font_cfg_t cfg = {.data = d->font_data, .size = d->font_size, .cache_bytes = font_cache(d)};
    const cart_err_t err = cart_font_create(&sys, &cfg, &d->font);
    return err == CART_OK || complain("the font file is not usable", err);
}

/* One copy for the interface and the books, charged once. */
static bool charge_font(desk_t *d)
{
    if (!d->font) return true;
    const cart_font_cfg_t cfg = {.data = d->font_data, .size = d->font_size, .cache_bytes = font_cache(d)};
    const size_t bytes = cart_font_footprint(&cfg);
    cart_mem_account_t account = {.pool = CART_MEM_SYSTEM};
    cart_err_t err = cart_bind_service(d->host, CART_UI_SERVICE, CART_UI_VERSION, &account.svc_id);
    if (err == CART_OK) err = cart_mem_reserve(cart_host_memory(d->host), account, bytes, &d->font_ticket);
    if (err == CART_OK) err = cart_mem_commit(cart_host_memory(d->host), d->font_ticket, bytes);
    return err == CART_OK || complain("no memory for the font", err);
}

static bool create_modules(desk_t *d)
{
    const desk_cfg_t *c = &d->cfg;
    cart_err_t err = cart_posix_files_init(&d->files, c->library);
    if (err != CART_OK) {
        (void)fprintf(stderr, "cartos-host: cannot open library %s\n", c->library);
        d->files.root = -1;
        return false;
    }
    if (!map_font(d)) return false;
    err = cart_soft_panel_init(&d->panel, c->width, c->height, c->fmt);
    if (err != CART_OK) return complain("cannot create the panel", err);
    const uint32_t caps = (uint32_t)CART_UI_CAP_TOUCH | (c->fmt != CART_PIX_I1 ? (uint32_t)CART_UI_CAP_GRAY : 0u);
    const cart_ui_lvgl_cfg_t ui = {
        .sys = sys_of(d, DESK_SYS_HOST), .panel = cart_soft_panel_interface(&d->panel, c->dpi, caps), .font = d->font
    };
    err = cart_ui_lvgl_create(&ui, &d->ui);
    if (err != CART_OK) return complain("cannot start the interface", err);

    const cart_sys_hal_t reader_sys = sys_of(d, DESK_SYS_READER), audio_sys = sys_of(d, DESK_SYS_AUDIO);
    mod_ibreader_cfg_t reader = {
        .sys = &reader_sys, .files = cart_posix_files_interface(&d->files), .font = d->font,
        .doc_bytes = c->small ? SMALL_BOOK_BYTES : BOOK_BYTES
    };
    mod_audio_cfg_t audio = {
        .sys = &audio_sys, .files = reader.files, .pcm = c->pcm, .volume = 70u,
        .notify = {poke_audio, d}
    };
    if (c->threads) {
        reader.notify = (cart_notify_t){cart_worker_notify, &d->worker[0]};
        audio.notify = (cart_notify_t){cart_worker_notify, &d->worker[1]};
    }
    err = mod_timer_create(&ui.sys, &d->timer);
    if (err != CART_OK) return complain("cannot start timers", err);
    err = mod_ibreader_create(&reader, &d->reader);
    if (err != CART_OK) return complain("cannot start the reader", err);
    err = mod_audio_create(&audio, &d->audio);
    return err == CART_OK || complain("cannot start the player", err);
}

static bool create_host(desk_t *d)
{
    const desk_cfg_t *c = &d->cfg;
    const cart_profile_t *profile = c->small ? &cart_profile_reader : &cart_profile_desktop;
    const cart_static_app_t *bad = NULL;
    cart_err_t err = cart_registry_validate(c->apps, c->home, c->home, &bad);
    if (err != CART_OK) return complain(bad ? bad->id : "the table of applications is unusable", err);
    const cart_sys_hal_t sys = sys_of(d, DESK_SYS_HOST);
    cart_native_runner_init(&d->runner, &sys, c->apps);
    cart_static_loader_init(&d->loader, c->apps);
    const cart_host_cfg_t cfg = {
        .sys = sys,
        .runners[CART_ARCH_NATIVE] = cart_native_runner_interface(&d->runner),
        .loader = cart_static_loader_interface(&d->loader),
        .mode = c->home ? CART_HOST_MODE_LAUNCHER : CART_HOST_MODE_SINGLE_APP,
        .home_app_id = c->home, .fallback_app_id = c->home,
        .supported_abi_ver = CART_GUEST_ABI_VERSION,
        .memory = profile->memory,
        /* Native code cannot be stopped, and a computer may be busy elsewhere. */
        .event_wall_timeout_ms = 5000u,
        .pause_budget_insns = 20000u, .pause_wall_timeout_ms = 500u,
        .log_fn = log_line
    };
    d->host = cart_host_create(&cfg);
    if (!d->host) return complain("cannot create the host", CART_ERR_NOMEM);
    d->catalog = cart_mod_catalog_service(c->apps);
    err = cart_register_service(d->host, &d->catalog, NULL);
    const cart_service_t impls[DESK_SERVICES] = {
        cart_ui_lvgl_service(d->ui), mod_ibreader_service(d->reader),
        mod_timer_service(d->timer), mod_audio_service(d->audio)
    };
    if (err == CART_OK) {
        err = cart_profile_assemble(d->host, profile, impls, c->small ? DESK_SERVICES - 1u : DESK_SERVICES,
                                    d->service, DESK_SERVICES, &d->missing);
    }
    if (err != CART_OK) return complain("cannot register the services", err);
    if (!charge_font(d)) return false;
    if (c->home) {
        err = cart_registry_check(d->host, c->apps, c->home, NULL, NULL, NULL, NULL);
        /* Not the end: starting it will fail and say why. */
        if (err != CART_OK) (void)complain("the desktop cannot run on this host", err);
    }
    return true;
}

desk_t *desk_create(const desk_cfg_t *cfg)
{
    desk_t *d = (desk_t *)calloc(1u, sizeof(*d));
    if (!d) return NULL;
    d->cfg = *cfg;
    d->files.root = -1;
    d->audio_at = UINT64_MAX;
    atomic_init(&d->woken, false);
    atomic_init(&d->audio_poked, false);
    for (uint32_t i = 0u; i < DESK_SYS_COUNT; ++i) {
        d->sys[i].desk = d;
        atomic_init(&d->sys[i].live, 0u);
        atomic_init(&d->sys[i].fail, 0u);
        atomic_init(&d->sys[i].pass, 0u);
        if (cart_posix_hal_init(&d->sys[i].posix, NULL, NULL) != CART_OK) abort();
    }
    for (uint32_t i = 0u; i < 2u; ++i) {
        if (cart_worker_init(&d->worker[i]) != CART_OK) abort();
    }
    bool ok = create_modules(d) && create_host(d);
    if (ok && cfg->threads) {
        ok = cart_worker_start(&d->worker[0], mod_ibreader_work, d->reader) == CART_OK &&
             cart_worker_start(&d->worker[1], mod_audio_work, d->audio) == CART_OK;
        if (!ok) (void)complain("cannot start a thread", CART_ERR_NOMEM);
    }
    if (ok) return d;
    (void)desk_destroy(d);
    return NULL;
}

/* ---- End: no new work, no workers, then the modules, then the host ---- */

bool desk_destroy(desk_t *d)
{
    bool ok = true;
    if (d->host) cart_host_shutdown(d->host);
    for (uint32_t i = 0u; i < 2u; ++i) {
        if (d->worker[i].running) cart_worker_stop(&d->worker[i]);
        cart_worker_deinit(&d->worker[i]);
    }
    mod_timer_destroy(d->timer);
    mod_audio_destroy(d->audio);
    if (d->reader) {
        const cart_err_t err = mod_ibreader_destroy(d->reader);
        if (err != CART_OK) ok = complain("a book or page is still in use", err);
    }
    if (d->font_ticket != 0u) (void)cart_mem_release(cart_host_memory(d->host), d->font_ticket);
    if (d->host) {
        const cart_err_t err = cart_host_destroy(d->host);
        if (err != CART_OK) ok = complain("memory is still charged at the end", err);
    }
    if (d->ui) cart_ui_lvgl_destroy(d->ui);
    if (d->font) cart_font_destroy(d->font);
    if (d->font_data) (void)munmap((void *)(uintptr_t)d->font_data, d->font_size);
    cart_soft_panel_deinit(&d->panel);
    if (d->files.root >= 0) cart_posix_files_deinit(&d->files);
    for (uint32_t i = 0u; i < DESK_SYS_COUNT; ++i) {
        static const char *const names[DESK_SYS_COUNT] = {"host", "font", "reader", "audio"};
        cart_posix_hal_deinit(&d->sys[i].posix);
        const unsigned live = atomic_load(&d->sys[i].live);
        if (live == 0u) continue;
        (void)fprintf(stderr, "cartos-host: %u allocations of the %s were never freed\n", live, names[i]);
        ok = false;
    }
    free(d);
    return ok;
}

/* ---- Running ---- */

cart_err_t desk_start(desk_t *d, const char *app_id, const char *args)
{
    return cart_host_start(d->host, app_id, (const uint8_t *)args, args ? strlen(args) : 0u);
}

static uint32_t until(uint64_t now, uint64_t at)
{
    if (at == UINT64_MAX) return DESK_IDLE;
    return at <= now ? 0u : (uint32_t)((at - now + 999u) / 1000u);
}

/* What the workers would do, here and now. True if it may have caused more. */
static bool work_inline(desk_t *d)
{
    bool more = false;
    if (mod_ibreader_busy(d->reader)) {
        (void)mod_ibreader_work(d->reader);
        more = true;
    }
    const uint64_t now = sys_now(&d->sys[DESK_SYS_AUDIO]);
    if (atomic_exchange(&d->audio_poked, false) || now >= d->audio_at) {
        const uint32_t wait = mod_audio_work(d->audio);
        d->audio_at = wait == CART_WORK_IDLE ? UINT64_MAX : now + wait;
        more = more || wait == CART_WORK_NOW;
    }
    return more;
}

uint32_t desk_step(desk_t *d)
{
    bool more = false;
    atomic_store(&d->woken, false);
    if (d->stop == CART_STOP_NONE) {
        const cart_pump_result_t r = cart_host_pump(d->host, 50000u, 4000u);
        more = r.needs_more;
        d->stop = r.stop_reason;
        if (d->stop == CART_STOP_FALLBACK_FAILED) {
            cart_ui_lvgl_notice(d->ui, "CartOS", "桌面无法运行。请检查应用和存储，然后重新启动。");
        }
    }
    if (!d->cfg.threads && work_inline(d)) more = true;
    uint32_t wait = cart_ui_lvgl_tick(d->ui);
    const uint32_t timer = mod_timer_tick(d->timer);
    if (timer < wait) wait = timer;
    if (!d->cfg.threads) {
        const uint32_t audio = until(sys_now(&d->sys[DESK_SYS_AUDIO]), d->audio_at);
        if (audio < wait) wait = audio;
    }
    return more || atomic_load(&d->woken) ? 0u : wait;
}

const char *desk_foreground(const desk_t *d)
{
    for (uint32_t i = 0u; i < CART_STATIC_LOADER_SLOTS; ++i) {
        if (d->loader.slots[i].load_id != 0u && d->loader.slots[i].body) return d->loader.slots[i].app->id;
    }
    return "";
}

void desk_key(desk_t *d, uint32_t key)
{
    if (d->stop != CART_STOP_NONE) return;
    if (key == DESK_KEY_HOME) {
        /* Busy means a switch is under way; the next press will do. */
        if (d->cfg.home && strcmp(desk_foreground(d), d->cfg.home) != 0) {
            (void)cart_host_request_switch(d->host, d->cfg.home, NULL, 0u);
        }
        return;
    }
    if ((key == CART_KEY_PREV || key == CART_KEY_LEFT || key == CART_KEY_UP) &&
         cart_ui_lvgl_turn(d->ui, -1)) return;
    if ((key == CART_KEY_NEXT || key == CART_KEY_RIGHT || key == CART_KEY_DOWN) &&
         cart_ui_lvgl_turn(d->ui, 1)) return;
    const cart_event_t ev = {
        .type = CART_EV_KEY, .target_app_gen = cart_host_app_gen(d->host), .arg0 = key
    };
    if (ev.target_app_gen != 0u) (void)cart_post_event(d->host, &ev);
}

bool desk_audio(desk_t *d, cart_audio_state_t *out)
{
    if (d->cfg.small) return false;
    uint8_t resp[CART_AUDIO_STATE_SIZE];
    size_t len = sizeof(resp);
    const cart_service_t *s = &d->service[DESK_SERVICES - 1u];
    return s->call_sync(s->ctx, d->host, (cart_mem_account_t){0}, CART_AUDIO_OP_GET_STATE, NULL, 0u, resp,
                        &len) == CART_OK && cart_audio_state_decode(resp, len, out);
}
