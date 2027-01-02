#include "desk.h"

#include "cart_pixel_font.h"
#include "mod_catalog.h"
#include "paper_keys.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#if CARTOS_SANITIZED
#define EXEC_MS 1000u
#else
#define EXEC_MS 100u
#endif

#define KIB(n) ((uint32_t)(n) * 1024u)
#define FONT_CACHE  KIB(1024)
#define BOOK_BYTES  KIB(3072) /* 6 MiB in the profile: this and two pages */
#define SMALL_BOOK_BYTES KIB(1024) /* 2 MiB */
#define PLAYER_QUEUE_MS 100u
#define VOLUME_STEP 10

/* In front of every allocation, as large as any alignment needs. */
typedef union {
    size_t      size;
    max_align_t align;
} block_head_t;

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
    if (size > SIZE_MAX - sizeof(block_head_t)) return NULL;
    block_head_t *p = (block_head_t *)malloc(sizeof(*p) + size);
    if (!p) return NULL;
    p->size = size;
    atomic_fetch_add(&s->live, 1u);
    const size_t now = atomic_fetch_add(&d->heap, size) + size;
    size_t peak = atomic_load(&d->heap_peak);
    while (now > peak && !atomic_compare_exchange_weak(&d->heap_peak, &peak, now)) {}
    return p + 1;
}

static void sys_free(void *ctx, void *p)
{
    if (!p) return;
    block_head_t *head = (block_head_t *)p - 1;
    atomic_fetch_sub(&((desk_sys_t *)ctx)->live, 1u);
    atomic_fetch_sub(&((desk_sys_t *)ctx)->desk->heap, head->size);
    free(head);
}

static uint64_t real_now(void *ctx)
{
    desk_sys_t *s = (desk_sys_t *)ctx;
    const cart_sys_hal_t hal = cart_posix_hal_interface(&s->posix);
    return hal.now_us(hal.ctx);
}

static uint64_t sys_now(void *ctx)
{
    const desk_cfg_t *c = &((desk_sys_t *)ctx)->desk->cfg;
    return c->now_us ? c->now_us(c->ctx) : real_now(ctx);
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
#if CARTOS_WITH_WEREAD
static void poke_weread(void *ctx) { atomic_store(&((desk_t *)ctx)->weread_poked, true); }
#endif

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

#if CARTOS_WITH_VM
static void report_cart(const char *file, cart_err_t err)
{
    const char *why = err == CART_ERR_NOT_FOUND ? "file not found" :
                      err == CART_ERR_INVALID ? "invalid cartridge header or manifest" :
                      err == CART_ERR_VERSION ? "unsupported format or ISA" :
                      err == CART_ERR_NOMEM ? "out of memory" : "cannot read cartridge";
    (void)fprintf(stderr, "cartos-host: %s: %s (error %d)\n", file, why, (int)err);
}
#endif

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

const cart_profile_t *desk_profile(const desk_t *d)
{
    return d->cfg.player ? &cart_profile_player : d->cfg.small ? &cart_profile_reader : &cart_profile_desktop;
}

static uint32_t ui_bytes(const cart_profile_t *p) { return p->services[0].memory.max_app_bytes; }

/* The names of the files on a card are for applications that come with the system. */
static bool authorize(void *ctx, const char *app_id, const char *service, uint16_t version)
{
    (void)ctx;
    (void)version;
    if (strcmp(service, CART_DISK_SERVICE) == 0) return strcmp(app_id, "disk") == 0;
    if (strcmp(service, CART_WIFI_SERVICE) == 0) return strcmp(app_id, "settings") == 0;
    if (strcmp(service, CART_KEYS_SERVICE) == 0) { /* the two that read only want to know whether there is one */
        return strcmp(app_id, "settings") == 0 || strcmp(app_id, "weread") == 0 || strcmp(app_id, "inkbook_reader") == 0;
    }
    if (strcmp(service, "weread") == 0) return strcmp(app_id, "weread") == 0;
    return strcmp(service, CART_FILES_SERVICE) != 0 || strcmp(app_id, "music") == 0 ||
           strcmp(app_id, "inkbook_reader") == 0;
}

static void read_supply(void *ctx, cart_power_state_t *out) { *out = ((desk_t *)ctx)->supply; }

bool desk_battery_parse(const char *text, cart_power_state_t *out)
{
    *out = (cart_power_state_t){CART_POWER_NO_BATTERY, 0u};
    if (strcmp(text, "none") == 0) return true;
    char *end = NULL;
    const unsigned long percent = strtoul(text, &end, 10);
    if (end == text || percent > 100u) return false;
    out->percent = (uint32_t)percent;
    if (*end == '\0') return true;
    if (*end++ != ' ') return false;
    const uint32_t tells = (uint32_t)CART_POWER_EXTERNAL | (uint32_t)CART_POWER_TELLS;
    if (strcmp(end, "usb") == 0) out->flags = CART_POWER_EXTERNAL;
    else if (strcmp(end, "charging") == 0) out->flags = tells | (uint32_t)CART_POWER_CHARGING;
    else if (strcmp(end, "full") == 0) out->flags = tells | (uint32_t)CART_POWER_FULL;
    else return false;
    return true;
}

void desk_battery(desk_t *d, cart_power_state_t state) { d->supply = state; }

/* The window neither goes dark nor sleeps. */
static uint32_t tick_power(desk_t *d)
{
    mod_power_due_t due;
    const uint32_t wait = mod_power_tick(&d->power, d->host, &(mod_power_rules_t){.busy = false}, &due);
    const cart_power_state_t s = mod_power_state(&d->power);
    if (s.percent != d->supply_shown.percent || s.flags != d->supply_shown.flags) {
        d->supply_shown = s;
        cart_ui_lvgl_battery(d->ui, s.percent, mod_power_note(&s));
    }
    if (mod_power_low(&d->power)) cart_ui_lvgl_level(d->ui, "电量低", s.percent);
    return wait;
}

static bool load_full(void *ctx, const char *app_id, bool *out_on)
{
    const desk_t *d = (const desk_t *)ctx;
    for (uint32_t i = 0u; i < DESK_FULL; ++i) {
        if (strcmp(d->full[i].id, app_id) != 0) continue;
        *out_on = d->full[i].on;
        return true;
    }
    return false;
}

static void save_full(void *ctx, const char *app_id, bool on)
{
    desk_t *d = (desk_t *)ctx;
    for (uint32_t i = 0u; i < DESK_FULL; ++i) {
        if (d->full[i].id[0] != '\0' && strcmp(d->full[i].id, app_id) != 0) continue;
        (void)snprintf(d->full[i].id, sizeof(d->full[i].id), "%s", app_id);
        d->full[i].on = on;
        return;
    }
}

/* A script has its own clock, which starts at midnight. */
static uint32_t tick_status(desk_t *d)
{
    if (!d->cfg.status_bar) return UINT32_MAX;
    char name[96];
    mod_audio_name(d->audio, name, sizeof(name));
    cart_ui_lvgl_playing(d->ui, name);
    if (d->cfg.wifi) cart_ui_lvgl_network(d->ui, mod_wifi_connected(&d->wifi) ? CART_UI_LVGL_ONLINE : CART_UI_LVGL_OFFLINE);
    uint64_t s = sys_now(&d->sys[DESK_SYS_HOST]) / 1000000u;
    if (!d->cfg.now_us) {
        struct tm t;
        const time_t now = time(NULL);
        if (localtime_r(&now, &t)) s = (uint64_t)(t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec);
    }
    cart_ui_lvgl_clock(d->ui, (int32_t)(s / 60u % 1440u));
    return (uint32_t)(60u - s % 60u) * 1000u;
}

/* ---- Keys ---- */

static const char *scene_in_front(void *ctx) { return cart_ui_lvgl_scene(((desk_t *)ctx)->ui); }
static void act(void *ctx, uint32_t action) { desk_key((desk_t *)ctx, action); }

static void buzz(desk_t *d, uint32_t level)
{
    if (level == 0u || level >= PAPER_BUZZES) return;
    ++d->buzzes;
    d->buzz_ms = paper_buzz[level].ms;
}

static void felt(void *ctx)
{
    desk_t *d = (desk_t *)ctx;
    if (d->settings) buzz(d, mod_settings_get(d->settings, CART_SETTING_HAPTIC));
}

static size_t load_keys(void *ctx, uint8_t *buf, size_t cap)
{
    FILE *f = fopen(((desk_t *)ctx)->cfg.keys_file, "rb");
    if (!f) return 0u;
    const size_t n = fread(buf, 1u, cap, f);
    (void)fclose(f);
    return n;
}

static void save_keys(void *ctx, const uint8_t *buf, size_t len)
{
    const char *path = ((desk_t *)ctx)->cfg.keys_file;
    FILE *f = fopen(path, "wb");
    const bool ok = f && fwrite(buf, 1u, len, f) == len;
    if ((f && fclose(f) != 0) || !ok) (void)fprintf(stderr, "cartos-host: cannot write %s\n", path);
}

static cart_err_t create_keys(desk_t *d)
{
    const desk_cfg_t *c = &d->cfg;
    const cart_sys_hal_t sys = sys_of(d, DESK_SYS_HOST);
    if (!c->keys) return CART_OK;
    return mod_keys_create(&(mod_keys_cfg_t){
        .sys = &sys, .device = c->keys, .missing = c->keys_missing, .changeable = c->keys_file != NULL,
        .light = true, .scenes = cart_source_scenes(&d->source), .ctx = d, .scene = scene_in_front, .act = act, .felt = felt,
        .load = load_keys, .save = save_keys
    }, &d->keys);
}

static cart_disk_state_t disk_state(void *ctx) { return ((desk_t *)ctx)->disk_state; }

static cart_err_t disk_lend(void *ctx)
{
    desk_t *d = (desk_t *)ctx;
    (void)mod_audio_park(d->audio);
    d->disk_state = CART_DISK_WAITING;
    return CART_OK;
}

static void disk_take_back(void *ctx) { ((desk_t *)ctx)->disk_state = CART_DISK_OURS; }

void desk_computer(desk_t *d, cart_disk_state_t state)
{
    if (mod_disk_is_lent(&d->disk) || state <= CART_DISK_OURS) d->disk_state = state;
}

/* A window has no light of its own, so brightness and the time until the screen
 * goes dark are only numbers here. */
static void apply_setting(void *ctx, uint32_t id, uint32_t value)
{
    desk_t *d = (desk_t *)ctx;
    if (id == CART_SETTING_VOLUME) mod_audio_set_volume(d->audio, d->host, (uint8_t)value);
    if (id == CART_SETTING_HAPTIC && d->settings) buzz(d, value); /* to compare; not at the start */
}

static uint64_t unix_s(void)
{
    const time_t t = time(NULL);
    return t > 0 ? (uint64_t)t : 0u;
}

static void random_bytes(uint8_t *out, size_t n)
{
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(out, 1u, n, f) != n) memset(out, 0, n);
    if (f) (void)fclose(f);
}

#if CARTOS_WITH_WEREAD
static bool weread_picture(void *ctx, const uint8_t *data, size_t len, uint16_t max, uint8_t *grey, uint16_t *side)
{
    return mod_ibreader_picture(((desk_t *)ctx)->reader, data, len, max, grey, side);
}

/* Before the reader, which has its books from there. The pictures are the reader's. */
static cart_err_t create_weread(desk_t *d)
{
    const desk_cfg_t *c = &d->cfg;
    if (!c->weread) return CART_OK;
    if (c->untouched) return CART_ERR_DENIED;
    const cart_sys_hal_t sys = sys_of(d, DESK_SYS_WEREAD);
    const mod_weread_cfg_t cfg = {
        .sys = &sys, .net = c->weread, .cancel = c->weread_cancel, .root = c->library,
        .files = cart_posix_files_interface(&d->files), .store = cart_posix_store_interface(&d->files),
        .notify = c->threads ? (cart_notify_t){cart_worker_notify, &d->worker[2]} : (cart_notify_t){poke_weread, d},
        .picture = weread_picture, .picture_ctx = d
    };
    return mod_weread_create(&cfg, &d->weread);
}
#endif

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
    const uint32_t caps = (uint32_t)(c->player ? CART_UI_CAP_KEYS : CART_UI_CAP_TOUCH) |
                          (c->fmt != CART_PIX_I1 ? (uint32_t)CART_UI_CAP_GRAY : 0u) |
                          (c->fmt != CART_PIX_L8 ? (uint32_t)CART_UI_CAP_SLOW : 0u);
    const cart_ui_lvgl_cfg_t ui = {
        .sys = sys_of(d, DESK_SYS_HOST), .panel = cart_soft_panel_interface(&d->panel, c->dpi, caps), .font = d->font,
        .fallback = c->player ? &cart_pixel_12 : NULL, .app_bytes = c->player ? ui_bytes(&cart_profile_player) : 0u,
        .listen = c->player ? c->listen : (cart_listen_t){0}, .first_soft_key = c->player ? '3' : 0u,
        .icons = cart_source_icons(&d->source), .two_tone = c->fmt != CART_PIX_L8,
        .status_bar = c->status_bar, .full = {d, load_full, save_full}
    };
    err = cart_ui_lvgl_create(&ui, &d->ui);
    if (err != CART_OK) return complain("cannot start the interface", err);

    const cart_sys_hal_t reader_sys = sys_of(d, DESK_SYS_READER), audio_sys = sys_of(d, DESK_SYS_AUDIO);
    mod_ibreader_cfg_t reader = {
        .sys = &reader_sys, .files = cart_posix_files_interface(&d->files), .font = d->font,
        .store = c->untouched ? (cart_store_api_t){0} : cart_posix_store_interface(&d->files),
        .dirs = cart_posix_dirs_interface(&d->files), .two_tone = ui.two_tone, .unix_s = unix_s,
        .random = random_bytes,
        .doc_bytes = c->small ? SMALL_BOOK_BYTES : BOOK_BYTES
    };
    mod_audio_cfg_t audio = {
        .sys = &audio_sys, .files = reader.files, .dirs = cart_posix_dirs_interface(&d->files), .pcm = c->pcm, .volume = 70u,
        .notify = {poke_audio, d},
        .bytes = c->player ? KIB(40) : 0u, .queue_ms = c->player ? PLAYER_QUEUE_MS : 0u
    };
    const mod_files_cfg_t names = {
        .sys = &ui.sys, .dirs = cart_posix_dirs_interface(&d->files), .bytes = c->player ? KIB(12) : 0u
    };
    if (c->threads) {
        reader.notify = (cart_notify_t){cart_worker_notify, &d->worker[0]};
        audio.notify = (cart_notify_t){cart_worker_notify, &d->worker[1]};
    }
    err = mod_timer_create(&ui.sys, &d->timer);
    if (err != CART_OK) return complain("cannot start timers", err);
    err = mod_files_create(&names, &d->names);
    if (err != CART_OK) return complain("cannot list files", err);
#if CARTOS_WITH_WEREAD
    err = c->player ? CART_OK : create_weread(d);
    if (err != CART_OK) return complain("cannot start WeRead", err);
    if (d->weread) reader.books = mod_weread_books(d->weread);
#endif
    if (!c->player) err = mod_ibreader_create(&reader, &d->reader);
    if (err != CART_OK) return complain("cannot start the reader", err);
    err = mod_audio_create(&audio, &d->audio);
    if (err != CART_OK) return complain("cannot start the player", err);
    err = create_keys(d);
    if (err != CART_OK) return complain("cannot start the keys", err);
    if (!c->player && !c->wifi && !c->keys_file) return true;
    const mod_settings_cfg_t settings = {
        .sys = &ui.sys, .ctx = d, .apply = apply_setting,
        .offered = !c->player ? 1u << CART_SETTING_LIGHT | 1u << CART_SETTING_WARMTH | 1u << CART_SETTING_SLEEP |
                   (c->keys ? 1u << CART_SETTING_HAPTIC : 0u) :
                   1u << CART_SETTING_VOLUME | 1u << CART_SETTING_BRIGHTNESS | 1u << CART_SETTING_SCREEN_OFF |
                   (ui.two_tone ? 1u << CART_SETTING_LIGHT | 1u << CART_SETTING_WARMTH : 0u) |
                   1u << CART_SETTING_VISUAL | (c->battery ? 1u << CART_SETTING_SLEEP : 0u)
    };
    err = mod_settings_create(&settings, &d->settings);
    return err == CART_OK || complain("cannot start the settings", err);
}

#if CARTOS_WITH_VM
static bool mount_carts(desk_t *d, cart_host_cfg_t *cfg)
{
    const desk_cfg_t *c = &d->cfg;
    cart_err_t err = cart_posix_files_init(&d->cart_files, c->carts_dir);
    if (err != CART_OK) return complain(c->carts_dir, err);
    const uint16_t cap = c->single_cart ? 1u : DESK_MAX_CARTS;
    cart_ext_app_t *ext = (cart_ext_app_t *)sys_alloc(cfg->sys.ctx, cap * sizeof(*ext));
    if (!ext) return complain("cartridge directory", CART_ERR_NOMEM);
    cart_source_init(&d->source, c->single_cart ? NULL : c->apps, ext, cap);
    d->source.icon_side = (uint16_t)(c->player ? CART_ICON_SIDE / 2u : CART_ICON_SIDE);
    d->source.icons = (uint8_t *)sys_alloc(cfg->sys.ctx, (size_t)cap * d->source.icon_side * d->source.icon_side / 2u);
    if (!d->source.icons) return complain("icons", CART_ERR_NOMEM);
    if (c->keys_file) {
        d->source.scenes = (cart_ext_scenes_t *)sys_alloc(cfg->sys.ctx, cap * sizeof(*d->source.scenes));
        if (!d->source.scenes) return complain("scenes", CART_ERR_NOMEM);
    }
    const cart_loader_cfg_t lc = {
        .sys = cfg->sys, .files = cart_posix_files_interface(&d->cart_files),
        .isa_flags = cart_rv32vm_isa_flags(), .find = cart_source_find_location, .find_ctx = &d->source
    };
    cart_loader_init(&d->cart_loader, &lc);
    cart_rv32vm_runner_init(&d->vm_runner, &cfg->sys);
    cfg->runners[CART_ARCH_RV32IM] = cart_rv32vm_runner_interface(&d->vm_runner);
    cfg->max_app_ram_bytes = KIB(256);
    cfg->max_app_image_bytes = KIB(256);
    const cart_app_loader_t files = cart_loader_interface(&d->cart_loader);
    if (c->single_cart) {
        cfg->loader = files;
        err = cart_source_add_file(&d->source, &d->cart_loader, c->single_cart, true);
        if (err != CART_OK) report_cart(c->single_cart, err);
        return err == CART_OK;
    }
    cart_loader_pair_init(&d->loader_pair, &cfg->loader, &files);
    cfg->loader = cart_loader_pair_interface(&d->loader_pair);
    char (*names)[CART_POSIX_NAME_MAX] = sys_alloc(cfg->sys.ctx, cap * sizeof(*names));
    if (!names) return complain("cartridge names", CART_ERR_NOMEM);
    size_t n;
    err = cart_posix_scan_carts(&d->cart_files, names, cap, &n);
    if (err == CART_OK) {
        for (size_t i = 0; i < n; ++i) {
            const cart_err_t added = cart_source_add_file(&d->source, &d->cart_loader, names[i], true);
            if (added == CART_ERR_BUSY) continue; /* built-in or earlier filename wins */
            if (added != CART_OK) report_cart(names[i], added);
        }
    }
    sys_free(cfg->sys.ctx, names);
    return err == CART_OK || complain(c->carts_dir, err);
}
#endif

static bool create_host(desk_t *d)
{
    const desk_cfg_t *c = &d->cfg;
    const cart_profile_t *profile = desk_profile(d);
    const cart_static_app_t *bad = NULL;
    cart_err_t err = CART_OK;
    if (c->single_cart && (c->home || !c->carts_dir)) return complain("single cartridge", CART_ERR_INVALID);
    if (!c->single_cart) {
        err = cart_registry_validate(c->apps, c->home, c->home, &bad);
        if (err != CART_OK) return complain(bad ? bad->id : "the table of applications is unusable", err);
    }
    cart_sys_hal_t sys = sys_of(d, DESK_SYS_HOST);
    /* Guest timers and audio follow replay time. Core and the VM must share a
     * real clock so that a stuck event cannot freeze its own deadline. */
    sys.now_us = real_now;
    cart_host_cfg_t cfg = {
        .sys = sys,
        .mode = c->home ? CART_HOST_MODE_LAUNCHER : CART_HOST_MODE_SINGLE_APP,
        .home_app_id = c->home, .fallback_app_id = c->home,
        .supported_abi_ver = CART_GUEST_ABI_VERSION,
        .memory = profile->memory,
        .authorize_svc = authorize,
        .event_exec_timeout_ms = c->exec_timeout_ms ? c->exec_timeout_ms : EXEC_MS,
        .event_wall_timeout_ms = 5000u,
        .pause_budget_insns = 20000u, .pause_wall_timeout_ms = 500u,
        .log_fn = log_line
    };
    if (!c->single_cart) {
        cart_source_init(&d->source, c->apps, NULL, 0u);
        cart_native_runner_init(&d->runner, &sys, c->apps);
        cart_static_loader_init(&d->loader, c->apps);
        cfg.runners[CART_ARCH_NATIVE] = cart_native_runner_interface(&d->runner);
        cfg.loader = cart_static_loader_interface(&d->loader);
    }
    if (c->carts_dir) {
#if CARTOS_WITH_VM
        if (!mount_carts(d, &cfg)) return false;
#else
        return complain("built without CARTOS_WITH_VM", CART_ERR_VERSION);
#endif
    }
    d->host = cart_host_create(&cfg);
    if (!d->host) return complain("cannot create the host", CART_ERR_NOMEM);
    d->catalog = cart_mod_catalog_source_service(&d->source);
    err = cart_register_service(d->host, &d->catalog, NULL);
    cart_service_t impls[DESK_SERVICES] = {cart_ui_lvgl_service(d->ui), mod_timer_service(d->timer)};
    d->services = 2u;
    if (d->reader) impls[d->services++] = mod_ibreader_service(d->reader);
    if (d->settings) impls[d->services++] = mod_settings_service(d->settings);
    if (c->battery) {
        const cart_sys_hal_t replay = sys_of(d, DESK_SYS_HOST); /* its clock, if it is one */
        d->supply = c->supply;
        d->supply_shown.percent = CART_POWER_NO_BATTERY;
        mod_power_init(&d->power, &(mod_power_cfg_t){.sys = &replay, .ctx = d, .read = read_supply});
        impls[d->services++] = mod_power_service(&d->power);
    }
    if (c->disk) {
        d->disk_state = CART_DISK_OURS;
        mod_disk_init(&d->disk, &(mod_disk_port_t){d, disk_state, disk_lend, disk_take_back});
        impls[d->services++] = mod_disk_service(&d->disk);
    }
    if (c->wifi) {
        pretend_wifi_init(&d->networks);
        const mod_wifi_port_t port = pretend_wifi_port(&d->networks);
        mod_wifi_init(&d->wifi, &port);
        impls[d->services++] = mod_wifi_service(&d->wifi);
    }
    if (c->keys_file) impls[d->services++] = mod_keys_service(d->keys);
    impls[d->services++] = mod_files_service(d->names);
    if (!c->small) impls[d->services++] = mod_audio_service(d->audio);
    if (err == CART_OK) {
        err = cart_profile_assemble(d->host, profile, impls, d->services,
                                    d->service, DESK_SERVICES, &d->missing);
    }
#if CARTOS_WITH_WEREAD
    if (err == CART_OK && d->weread) {
        d->weread_service = mod_weread_service(d->weread);
        err = cart_register_service(d->host, &d->weread_service, NULL);
    }
#endif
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
#if CARTOS_WITH_VM
    d->cart_files.root = -1;
#endif
    d->files.root = -1;
    d->audio_at = UINT64_MAX;
#if CARTOS_WITH_WEREAD
    atomic_init(&d->weread_poked, false);
    d->weread_at = UINT64_MAX;
#endif
    atomic_init(&d->heap, 0u);
    atomic_init(&d->heap_peak, 0u);
    atomic_init(&d->woken, false);
    atomic_init(&d->audio_poked, false);
    for (uint32_t i = 0u; i < DESK_SYS_COUNT; ++i) {
        d->sys[i].desk = d;
        atomic_init(&d->sys[i].live, 0u);
        atomic_init(&d->sys[i].fail, 0u);
        atomic_init(&d->sys[i].pass, 0u);
        if (cart_posix_hal_init(&d->sys[i].posix, NULL, NULL) != CART_OK) abort();
    }
    for (uint32_t i = 0u; i < DESK_WORKERS; ++i) {
        if (cart_worker_init(&d->worker[i]) != CART_OK) abort();
    }
    bool ok = create_modules(d) && create_host(d);
    if (ok && cfg->threads) {
        ok = (!d->reader || cart_worker_start(&d->worker[0], mod_ibreader_work, d->reader) == CART_OK) &&
             cart_worker_start(&d->worker[1], mod_audio_work, d->audio) == CART_OK;
#if CARTOS_WITH_WEREAD
        ok = ok && (!d->weread || cart_worker_start(&d->worker[2], mod_weread_work, d->weread) == CART_OK);
#endif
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
#if CARTOS_WITH_WEREAD
    if (d->weread) mod_weread_stop(d->weread);
#endif
    for (uint32_t i = 0u; i < DESK_WORKERS; ++i) {
        if (d->worker[i].running) cart_worker_stop(&d->worker[i]);
        cart_worker_deinit(&d->worker[i]);
    }
    mod_timer_destroy(d->timer);
    mod_files_destroy(d->names);
    mod_settings_destroy(d->settings);
    mod_keys_destroy(d->keys);
    mod_audio_destroy(d->audio);
    if (d->reader) {
        const cart_err_t err = mod_ibreader_destroy(d->reader);
        if (err != CART_OK) ok = complain("a book or page is still in use", err);
    }
#if CARTOS_WITH_WEREAD
    if (mod_weread_destroy(d->weread) != CART_OK) ok = complain("a book of WeRead is still in use", CART_ERR_BUSY);
#endif
    if (d->font_ticket != 0u) (void)cart_mem_release(cart_host_memory(d->host), d->font_ticket);
    if (d->host) {
        const cart_err_t err = cart_host_destroy(d->host);
        if (err != CART_OK) ok = complain("memory is still charged at the end", err);
    }
    if (d->ui) cart_ui_lvgl_destroy(d->ui);
    if (d->font) cart_font_destroy(d->font);
    if (d->font_data) (void)munmap((void *)(uintptr_t)d->font_data, d->font_size);
    cart_soft_panel_deinit(&d->panel);
#if CARTOS_WITH_VM
    cart_posix_files_deinit(&d->cart_files);
    sys_free(&d->sys[DESK_SYS_HOST], d->source.ext);
    sys_free(&d->sys[DESK_SYS_HOST], d->source.icons);
    sys_free(&d->sys[DESK_SYS_HOST], d->source.scenes);
#endif
    if (d->files.root >= 0) cart_posix_files_deinit(&d->files);
    for (uint32_t i = 0u; i < DESK_SYS_COUNT; ++i) {
        static const char *const names[DESK_SYS_COUNT] = {"host", "font", "reader", "audio", "WeRead"};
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
    if (d->cfg.single_cart) app_id = d->source.ext[0].manifest.id;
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
    if (d->reader && mod_ibreader_busy(d->reader)) {
        (void)mod_ibreader_work(d->reader);
        more = true;
    }
    const uint64_t now = sys_now(&d->sys[DESK_SYS_AUDIO]);
    if (atomic_exchange(&d->audio_poked, false) || now >= d->audio_at) {
        const uint32_t wait = mod_audio_work(d->audio);
        d->audio_at = wait == CART_WORK_IDLE ? UINT64_MAX : now + wait;
        more = more || wait == CART_WORK_NOW;
    }
#if CARTOS_WITH_WEREAD
    const uint64_t then = sys_now(&d->sys[DESK_SYS_WEREAD]);
    if (d->weread && (atomic_exchange(&d->weread_poked, false) || then >= d->weread_at)) {
        const uint32_t wait = mod_weread_work(d->weread);
        d->weread_at = wait == CART_WORK_IDLE ? UINT64_MAX : then + wait;
        more = more || wait == CART_WORK_NOW;
    }
#endif
    return more;
}

uint32_t desk_step(desk_t *d)
{
    bool more = false;
    atomic_store(&d->woken, false);
    if (d->stop == CART_STOP_NONE) {
        const cart_pump_result_t r = cart_host_pump(d->host, 50000u, 4000u);
#if CARTOS_WITH_VM
        cart_rv32vm_fault_t *fault = &d->vm_runner.fault;
        if (fault->what) {
            (void)fprintf(stderr, "cartos-host: VM %s pc=0x%08x addr=0x%08x\n",
                          fault->what, fault->pc, fault->addr);
            *fault = (cart_rv32vm_fault_t){0};
        }
#endif
        /* The desktop file loader reads one chunk per poll. No I/O thread
         * will wake us to request the next one. */
        more = r.needs_more || r.waiting_load;
        d->stop = r.stop_reason;
        if (d->stop == CART_STOP_FALLBACK_FAILED) {
            cart_ui_lvgl_notice(d->ui, "CartOS", "桌面无法运行。请检查应用和存储，然后重新启动。");
        }
    }
    if (!d->cfg.threads && work_inline(d)) more = true;
    if (mod_files_tick(d->names)) more = true;
    const uint32_t status = tick_status(d);
    uint32_t wait = cart_ui_lvgl_tick(d->ui);
    if (status < wait) wait = status;
    const uint32_t timer = mod_timer_tick(d->timer);
    if (timer < wait) wait = timer;
    const uint32_t keys = d->keys ? mod_keys_tick(d->keys) : UINT32_MAX;
    if (keys < wait) wait = keys;
    const uint32_t power = d->cfg.battery && d->host ? tick_power(d) : UINT32_MAX;
    if (power < wait) wait = power;
    const uint32_t disk = d->cfg.disk && d->host ? mod_disk_tick(&d->disk, d->host) : UINT32_MAX;
    if (disk < wait) wait = disk;
    if (d->cfg.wifi && d->host) {
        const uint32_t wifi = pretend_wifi_wait(&d->networks, sys_now(&d->sys[DESK_SYS_HOST]));
        mod_wifi_tick(&d->wifi, d->host);
        if (wifi < wait) wait = wifi;
    }
    if (!d->cfg.threads) {
        const uint32_t audio = until(sys_now(&d->sys[DESK_SYS_AUDIO]), d->audio_at);
        if (audio < wait) wait = audio;
#if CARTOS_WITH_WEREAD
        const uint32_t weread = until(sys_now(&d->sys[DESK_SYS_WEREAD]), d->weread_at);
        if (weread < wait) wait = weread;
#endif
    }
    return more || atomic_load(&d->woken) ? 0u : wait;
}

const char *desk_foreground(const desk_t *d)
{
    const char *id = d && d->host ? cart_host_app_id(d->host) : NULL;
    return id ? id : "";
}

bool desk_audio(desk_t *d, cart_audio_state_t *out)
{
    if (d->cfg.small || !d->host) return false;
    uint8_t resp[CART_AUDIO_STATE_SIZE];
    size_t len = sizeof(resp);
    const cart_service_t *s = &d->service[d->services - 1u]; /* audio comes last */
    return s->call_sync(s->ctx, d->host, (cart_mem_account_t){0}, CART_AUDIO_OP_GET_STATE, NULL, 0u, resp,
                        &len) == CART_OK && cart_audio_state_decode(resp, len, out);
}

size_t desk_peak_bytes(const desk_t *d) { return atomic_load(&d->heap_peak); }

/* Work in every application, and tell the one in front. */
static void change_volume(desk_t *d, int way)
{
    if (d->cfg.small) return;
    const int v = mod_audio_volume(d->audio);
    if (d->cfg.player) {
        mod_settings_note(d->settings, d->host, CART_SETTING_VOLUME, (uint32_t)v);
        cart_ui_lvgl_level(d->ui, "音量", mod_settings_step(d->settings, d->host, CART_SETTING_VOLUME, way));
        return;
    }
    const int to = v + way * VOLUME_STEP;
    mod_audio_set_volume(d->audio, d->host, (uint8_t)(to < 0 ? 0 : to > 100 ? 100 : to));
    if (d->cfg.keys_file) cart_ui_lvgl_level(d->ui, "音量", mod_audio_volume(d->audio));
}

static void change_light(desk_t *d, int way)
{
    if (!d->settings) return;
    const uint32_t id = d->cfg.player ? CART_SETTING_BRIGHTNESS : CART_SETTING_LIGHT;
    cart_ui_lvgl_level(d->ui, d->cfg.player ? "亮度" : "前光", mod_settings_step(d->settings, d->host, id, way));
}

void desk_key(desk_t *d, uint32_t key)
{
    if (d->stop != CART_STOP_NONE || key == CART_ACTION_NONE) return;
    if (key == DESK_KEY_HOME) {
        /* Busy means a switch is under way; the next press will do. */
        const char *front = cart_host_app_id(d->host);
        if (d->cfg.home && (!front || strcmp(front, d->cfg.home) != 0)) {
            (void)cart_host_request_switch(d->host, d->cfg.home, NULL, 0u);
        }
        return;
    }
    if (key == DESK_KEY_VOLUME_UP || key == DESK_KEY_VOLUME_DOWN) {
        change_volume(d, key == DESK_KEY_VOLUME_UP ? 1 : -1);
        return;
    }
    if (key == DESK_KEY_BRIGHTER || key == DESK_KEY_DIMMER) {
        change_light(d, key == DESK_KEY_BRIGHTER ? 1 : -1);
        return;
    }
    if (key >= DESK_KEY_SOFT && key < DESK_KEY_SOFT + CART_ACTION_SOFT_KEYS) {
        (void)cart_ui_lvgl_soft_key(d->ui, key - DESK_KEY_SOFT);
        return;
    }
    if (key > CART_ACTION_SCENE_LAST || cart_ui_lvgl_key(d->ui, key)) return;
    if ((key == CART_KEY_PREV || key == CART_KEY_LEFT || key == CART_KEY_UP) &&
         cart_ui_lvgl_turn(d->ui, -1)) return;
    if ((key == CART_KEY_NEXT || key == CART_KEY_RIGHT || key == CART_KEY_DOWN) &&
         cart_ui_lvgl_turn(d->ui, 1)) return;
    const cart_event_t ev = {
        .type = CART_EV_KEY, .target_app_gen = cart_host_app_gen(d->host), .arg0 = key
    };
    if (ev.target_app_gen != 0u) (void)cart_post_event(d->host, &ev);
}
