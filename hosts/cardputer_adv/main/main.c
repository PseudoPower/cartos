/* A music player: launcher, Music and Settings on ui_lvgl, sound, a card with MP3
 * files and with more applications, which can be lent to a computer.
 * The main task runs CartOS, draws and reads the keyboard, one worker decodes. */
#include "board.h"

#include "cart_audio_v1.h"
#include "cart_disk_v1.h"
#include "cart_esp32.h"
#include "cart_pixel_font.h"
#include "cart_profile.h"
#include "cart_ui_lvgl.h"
#include "mod_audio.h"
#include "mod_catalog.h"
#include "mod_disk.h"
#include "mod_library.h"
#include "mod_power.h"
#include "mod_settings.h"
#include "mod_timer.h"
#include "native_runner.h"
#include "ref_apps.h"
#include "rv32vm_runner.h"
#include "static_loader.h"
#include "usb_disk.h"

#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define KIB(n)        ((uint32_t)(n) * 1024u)
#define HOME          "launcher"
#define PLAYER        "music"
#define LENDER        "disk"
#define SERVICES      7u
#define AUDIO_BYTES   KIB(40)
#define LIBRARY_BYTES KIB(12)
#define AUDIO_STACK   KIB(24)
#define REPEAT_AFTER  400 /* ms */
#define REPEAT_EVERY  120
#define REPORT_EVERY  10000
#define CARD_EVERY    1000
#define PARK_MS       2000 /* a slow card may keep the music busy */
#define ICON_SIDE     (CART_ICON_SIDE / 2u)
#define CARTS         16u /* from the card, at most; each takes 2.5 KiB */
/* In the store, next to CART_SETTING_*. */
#define STORE_POSITION 100u
#define STORE_DURATION 101u
/* The last sleep, to learn what it takes. */
#define STORE_SLEPT    102u /* s */
#define STORE_BEFORE   103u /* mV */
#define STORE_AFTER    104u
#define CART_NAME     96u /* of a file, with its NUL */
/* For one application from the card. Some 150 KiB are free while music plays. */
#define CART_RAM      KIB(48)
#define CART_IMAGE    KIB(64)

/* What the keys mean to the host itself, next to CART_KEY_*. */
enum { KEY_HOME = 100, KEY_VOLUME_UP, KEY_VOLUME_DOWN, KEY_BRIGHTER, KEY_DIMMER, KEY_SCREEN,
       KEY_SOFT = 110 /* to 114: 3 to 7, right below the screen */ };

static const char TAG[] = "player";

static struct {
    cart_esp32_hal_t     hal, audio_hal;
    cart_esp32_files_t   files, cart_files;
    cart_esp32_worker_t  worker;
    cart_ui_lvgl_t      *ui;
    mod_audio_t         *audio;
    mod_library_t       *library;
    mod_settings_t      *settings;
    mod_timer_t         *timer;
    mod_disk_t           disk;
    mod_power_t          power;
    cart_power_state_t   supply;    /* as shown */
    cart_native_runner_t runner;
    cart_rv32vm_runner_t vm_runner;
    cart_static_loader_t loader;
    cart_loader_t        cart_loader;
    cart_loader_pair_t   loaders;
    cart_source_t        source;
    cart_service_t       catalog;
    cart_service_t       service[SERVICES]; /* audio last */
    cart_host_t         *host;
    cart_stop_reason_t   stop;
    uint32_t             held;      /* key that repeats, 0 = none */
    char                 held_char;
    int64_t              repeat_at; /* ms, like all of these */
    int64_t              report_at;
    int64_t              card_at;
    bool                 dark;
    bool                 fn;        /* held */
    uint32_t             drawing_us; /* in all */
} d;

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static void must(cart_err_t err, const char *what)
{
    if (err == CART_OK) return;
    ESP_LOGE(TAG, "%s: error %d", what, (int)err);
    abort(); /* restarts, with the reason on the serial port */
}

static void log_line(void *ctx, const char *app_id, int level, const char *msg, size_t len)
{
    (void)ctx;
    ESP_LOGI(TAG, "%s (%d): %.*s", app_id, level, (int)len, msg);
}

/* The names of the files on a card are nobody's business but the player's. No
 * application from a card can have its ID, see cart_source_add_file. */
static bool authorize(void *ctx, const char *app_id, const char *service, uint16_t version)
{
    (void)ctx;
    (void)version;
    if (strcmp(service, CART_DISK_SERVICE) == 0) return strcmp(app_id, LENDER) == 0;
    return strcmp(service, CART_LIBRARY_SERVICE) != 0 || strcmp(app_id, PLAYER) == 0;
}

static bool load_setting(void *ctx, uint32_t id, uint32_t *out)
{
    (void)ctx;
    return adv_store_load(id, out);
}

static void save_setting(void *ctx, uint32_t id, uint32_t value)
{
    (void)ctx;
    adv_store_save(id, value);
}

static bool load_place(void *ctx, mod_audio_place_t *out)
{
    (void)ctx;
    size_t len = sizeof(out->uri);
    if (!adv_store_load_bytes("uri", out->uri, &len)) return false;
    out->uri_len = (uint16_t)len;
    out->position_ms = out->duration_ms = 0u;
    (void)adv_store_load(STORE_POSITION, &out->position_ms);
    (void)adv_store_load(STORE_DURATION, &out->duration_ms);
    return true;
}

static void save_place(void *ctx, const mod_audio_place_t *p, bool new_uri)
{
    (void)ctx;
    if (new_uri) {
        /* Whenever the power goes, a position never belongs to another file. */
        adv_store_save(STORE_POSITION, 0u);
        adv_store_save_bytes("uri", p->uri, p->uri_len);
        adv_store_save(STORE_DURATION, p->duration_ms);
    }
    if (!new_uri || p->position_ms != 0u) adv_store_save(STORE_POSITION, p->position_ms);
}

/* The others are looked up when they matter. */
static void apply_setting(void *ctx, uint32_t id, uint32_t value)
{
    (void)ctx;
    if (id == CART_SETTING_VOLUME) mod_audio_set_volume(d.audio, d.host, (uint8_t)value);
    if (id == CART_SETTING_BRIGHTNESS && !d.dark) adv_lcd_light(value);
}

static void read_supply(void *ctx, cart_power_state_t *out)
{
    (void)ctx;
    const unsigned mv = adv_battery_mv();
    if (mv != 0u) out->percent = mod_power_lithium(mv);
    if (adv_usb_connected()) out->flags = CART_POWER_EXTERNAL;
}

/* ---- The card, lent to a computer ---- */

static cart_disk_state_t disk_state(void *ctx)
{
    (void)ctx;
    switch (usb_disk_state()) {
    case USB_DISK_WAITING: return CART_DISK_WAITING;
    case USB_DISK_IN_USE:  return CART_DISK_LENT;
    case USB_DISK_EJECTED: return CART_DISK_EJECTED;
    case USB_DISK_FAILED:  return CART_DISK_FAILED;
    default:               return d.files.root ? CART_DISK_OURS : CART_DISK_NO_CARD;
    }
}

static cart_err_t disk_lend(void *ctx)
{
    (void)ctx;
    const int64_t until = now_ms() + PARK_MS;
    while (!mod_audio_park(d.audio)) {
        if (now_ms() >= until) return CART_ERR_BUSY;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    (void)mod_audio_tick(d.audio); /* the place */
    if (!usb_disk_start(adv_sd_card())) return CART_ERR_IO;
    d.files.root = d.cart_files.root = NULL; /* nothing opens from now on */
    return CART_OK;
}

/* What the computer did to the card, only a new start finds out. */
static void disk_take_back(void *ctx)
{
    (void)ctx;
    usb_disk_stop();
    esp_restart();
}

static void create_modules(const cart_sys_hal_t *sys, const cart_sys_hal_t *audio_sys)
{
    const cart_ui_lvgl_cfg_t ui = {
        .sys = *sys, .panel = adv_lcd_panel((uint32_t)CART_UI_CAP_KEYS | (uint32_t)CART_UI_CAP_GRAY),
        .fallback = &cart_pixel_12, .app_bytes = cart_profile_player.services[0].memory.max_app_bytes,
        .listen = adv_audio_listen(), .icons = cart_source_icons(&d.source), .first_soft_key = '3'
    };
    must(cart_ui_lvgl_create(&ui, &d.ui), "interface");
    const mod_audio_cfg_t audio = {
        .sys = audio_sys, .files = cart_esp32_files_interface(&d.files),
        .dirs = cart_esp32_dirs_interface(&d.files), .pcm = adv_audio_pcm(),
        .keep = {.load = load_place, .save = save_place},
        .notify = {cart_esp32_worker_notify, &d.worker}, .volume = 50u, .bytes = AUDIO_BYTES, .queue_ms = 100u
    };
    must(mod_audio_create(&audio, &d.audio), "audio");
    const mod_settings_cfg_t settings = {
        .sys = sys, .load = load_setting, .save = save_setting, .apply = apply_setting,
        .offered = 1u << CART_SETTING_VOLUME | 1u << CART_SETTING_BRIGHTNESS | 1u << CART_SETTING_SCREEN_OFF |
                   1u << CART_SETTING_VISUAL | 1u << CART_SETTING_SLEEP
    };
    must(mod_settings_create(&settings, &d.settings), "settings");
    const mod_library_cfg_t library = {
        .sys = sys, .dirs = cart_esp32_dirs_interface(&d.files), .bytes = LIBRARY_BYTES
    };
    must(mod_library_create(&library, &d.library), "library");
    must(mod_timer_create(sys, &d.timer), "timer");
    mod_power_init(&d.power, &(mod_power_cfg_t){.sys = sys, .read = read_supply});
    d.supply.percent = CART_POWER_NO_BATTERY;
    mod_disk_init(&d.disk, &(mod_disk_port_t){.state = disk_state, .lend = disk_lend, .take_back = disk_take_back});
}

static void create_host(const cart_sys_hal_t *sys)
{
    const cart_registry_t *apps = &cart_ref_player_disk_apps;
    cart_native_runner_init(&d.runner, sys, apps);
    cart_static_loader_init(&d.loader, apps);
    cart_rv32vm_runner_init(&d.vm_runner, sys);
    cart_loader_init(&d.cart_loader, &(cart_loader_cfg_t){
        .sys = *sys, .files = cart_esp32_files_interface(&d.cart_files), .isa_flags = cart_rv32vm_isa_flags(),
        .find = cart_source_find_location, .find_ctx = &d.source
    });
    const cart_app_loader_t builtin = cart_static_loader_interface(&d.loader);
    const cart_app_loader_t card = cart_loader_interface(&d.cart_loader);
    cart_loader_pair_init(&d.loaders, &builtin, &card);
    cart_host_cfg_t cfg = {
        .sys = *sys, .mode = CART_HOST_MODE_LAUNCHER, .home_app_id = HOME, .fallback_app_id = HOME,
        .supported_abi_ver = CART_GUEST_ABI_VERSION, .memory = cart_profile_player.memory,
        .max_app_ram_bytes = CART_RAM, .max_app_image_bytes = CART_IMAGE,
        .authorize_svc = authorize,
        /* Listing a large folder from a slow card is one event. */
        .event_exec_timeout_ms = 5000u, .event_wall_timeout_ms = 10000u,
        .pause_budget_insns = 20000u, .pause_wall_timeout_ms = 500u, .log_fn = log_line
    };
    cfg.runners[CART_ARCH_NATIVE] = cart_native_runner_interface(&d.runner);
    cfg.runners[CART_ARCH_RV32IM] = cart_rv32vm_runner_interface(&d.vm_runner);
    cfg.loader = cart_loader_pair_interface(&d.loaders);
    d.host = cart_host_create(&cfg);
    if (!d.host) must(CART_ERR_NOMEM, "host");
    d.catalog = cart_mod_catalog_source_service(&d.source);
    must(cart_register_service(d.host, &d.catalog, NULL), "catalog");
    const cart_service_t impls[SERVICES] = {
        cart_ui_lvgl_service(d.ui), mod_timer_service(d.timer), mod_library_service(d.library),
        mod_settings_service(d.settings), mod_disk_service(&d.disk), mod_power_service(&d.power),
        mod_audio_service(d.audio)
    };
    must(cart_profile_assemble(d.host, &cart_profile_player, impls, SERVICES, d.service, SERVICES, NULL), "services");
}

/* ---- Keys ---- */

/* "" while none is loaded. */
static const char *in_front(void)
{
    for (uint32_t i = 0u; i < CART_STATIC_LOADER_SLOTS; ++i) {
        if (d.loader.slots[i].load_id != 0u && d.loader.slots[i].body) return d.loader.slots[i].app->id;
    }
    for (uint32_t i = 0u; i < CART_LOADER_SLOTS; ++i) {
        if (d.cart_loader.slots[i].load_id != 0u && d.cart_loader.slots[i].body) return d.cart_loader.slots[i].app_id;
    }
    return "";
}

static void post_key(uint32_t key)
{
    const cart_event_t ev = {.type = CART_EV_KEY, .target_app_gen = cart_host_app_gen(d.host), .arg0 = key};
    if (ev.target_app_gen != 0u) (void)cart_post_event(d.host, &ev);
}

/* Work in every application, and tell the one in front. */
static void change(uint32_t key)
{
    const bool volume = key == KEY_VOLUME_UP || key == KEY_VOLUME_DOWN;
    const uint32_t id = volume ? CART_SETTING_VOLUME : CART_SETTING_BRIGHTNESS;
    if (volume) mod_settings_note(d.settings, d.host, id, mod_audio_volume(d.audio));
    const int way = key == KEY_VOLUME_UP || key == KEY_BRIGHTER ? 1 : -1;
    const uint32_t to = mod_settings_step(d.settings, d.host, id, way);
    if (!d.dark) cart_ui_lvgl_level(d.ui, volume ? "音量" : "亮度", to);
}

static void act(uint32_t key)
{
    if (d.stop != CART_STOP_NONE) return;
    if (key == KEY_HOME && mod_disk_is_lent(&d.disk)) key = CART_KEY_BACK; /* which asks first */
    if (key == KEY_HOME) {
        /* Busy means a switch is under way; the next press will do. */
        if (strcmp(in_front(), HOME) != 0) (void)cart_host_request_switch(d.host, HOME, NULL, 0u);
    } else if (key >= KEY_VOLUME_UP && key <= KEY_DIMMER) {
        change(key);
    } else if (key >= KEY_SOFT) {
        (void)cart_ui_lvgl_soft_key(d.ui, key - KEY_SOFT);
    } else if (!cart_ui_lvgl_key(d.ui, key)) {
        post_key(key);
    }
}

/* The arrows are printed on ; , . and /. */
static uint32_t key_of(char c)
{
    if (c >= '3' && c <= '7') return KEY_SOFT + (uint32_t)(c - '3');
    switch (c) {
    case ';': return CART_KEY_UP;
    case '.': return CART_KEY_DOWN;
    case ',': return CART_KEY_LEFT;
    case '/': return CART_KEY_RIGHT;
    case ADV_KEY_ENTER: return CART_KEY_SELECT;
    case '`':
    case ADV_KEY_BACKSPACE: return CART_KEY_BACK;
    case ' ':
    case ADV_KEY_TAB: return CART_KEY_MENU; /* play and pause */
    case '[': return CART_KEY_PREV;
    case ']': return CART_KEY_NEXT;
    case '-': return d.fn ? KEY_DIMMER : KEY_VOLUME_DOWN;
    case '=': return d.fn ? KEY_BRIGHTER : KEY_VOLUME_UP;
    case ADV_KEY_G0: return KEY_SCREEN;
    case 'h': return KEY_HOME;
    default:  return 0u;
    }
}

static bool repeats(uint32_t key)
{
    return key == CART_KEY_UP || key == CART_KEY_DOWN || key == CART_KEY_LEFT || key == CART_KEY_RIGHT ||
           (key >= KEY_VOLUME_UP && key <= KEY_DIMMER);
}

static void set_dark(bool dark)
{
    ESP_LOGI(TAG, "screen %s", dark ? "off" : "on");
    d.dark = dark;
    mod_power_dark(&d.power, dark);
    cart_ui_lvgl_sleep(d.ui, dark);
    if (!dark) (void)cart_ui_lvgl_tick(d.ui); /* the picture first */
    adv_lcd_light(dark ? 0u : mod_settings_get(d.settings, CART_SETTING_BRIGHTNESS));
}

/* In a pocket the keys for the music work without a look at the screen. */
static bool act_in_the_dark(uint32_t key)
{
    if (key == KEY_VOLUME_UP || key == KEY_VOLUME_DOWN) {
        change(key);
        return true;
    }
    if (mod_disk_is_lent(&d.disk)) return false; /* no files, no music */
    uint32_t means = key;
    if (key == KEY_SOFT + 1u) means = CART_KEY_PREV;
    if (key == KEY_SOFT + 2u) means = CART_KEY_MENU;
    if (key == KEY_SOFT + 3u) means = CART_KEY_NEXT;
    if (means != CART_KEY_PREV && means != CART_KEY_MENU && means != CART_KEY_NEXT) return false;
    if (means == CART_KEY_MENU) mod_audio_toggle(d.audio, d.host);
    else mod_audio_step(d.audio, d.host, means == CART_KEY_NEXT ? 1 : -1);
    return true;
}

static void key_down(uint32_t key)
{
    mod_power_used(&d.power);
    if (d.dark) {
        if (d.stop == CART_STOP_NONE && act_in_the_dark(key)) return;
        d.held = 0u;
        set_dark(false);
    } else if (key == KEY_SCREEN) {
        set_dark(true);
    } else {
        if (key != 0u) act(key);
    }
}

/* seconds: for tests, 0 = until a key. */
static void go_to_sleep(uint32_t seconds)
{
    if (!d.dark) set_dark(true);
    if (mod_audio_is_playing(d.audio)) { /* the battery is empty */
        mod_audio_toggle(d.audio, d.host);
        vTaskDelay(pdMS_TO_TICKS(300)); /* until the card is at rest */
    }
    (void)mod_audio_tick(d.audio); /* the place */
    const unsigned before = adv_battery_mv();
    const int64_t from = now_ms();
    ESP_LOGI(TAG, "sleeps");
    adv_sleep(seconds);
    const uint32_t slept = (uint32_t)((now_ms() - from) / 1000);
    const unsigned after = adv_battery_mv();
    if (slept >= 60u || seconds != 0u) { /* not worth the flash otherwise */
        adv_store_save(STORE_SLEPT, slept);
        adv_store_save(STORE_BEFORE, before);
        adv_store_save(STORE_AFTER, after);
    }
    ESP_LOGI(TAG, "slept %u s, battery %u to %u mV", (unsigned)slept, before, after);
    d.held = 0u;
    mod_power_used(&d.power);
    set_dark(false);
}

static uint32_t tick_power(void)
{
    const mod_power_rules_t rules = {
        .screen_off_s = mod_settings_get(d.settings, CART_SETTING_SCREEN_OFF),
        .sleep_s = mod_settings_get(d.settings, CART_SETTING_SLEEP),
        .busy = mod_audio_is_playing(d.audio) || mod_disk_is_lent(&d.disk)
    };
    mod_power_due_t due;
    const uint32_t wait = mod_power_tick(&d.power, d.host, &rules, &due);
    if (due == MOD_POWER_SLEEP) go_to_sleep(0u);
    else if (due == MOD_POWER_DARKEN) set_dark(true);
    const cart_power_state_t s = mod_power_state(&d.power);
    if (s.percent != d.supply.percent || s.flags != d.supply.flags) {
        d.supply = s;
        cart_ui_lvgl_battery(d.ui, s.percent, mod_power_note(&s));
    }
    if (!d.dark && mod_power_low(&d.power)) cart_ui_lvgl_level(d.ui, "电量低", s.percent);
    return wait;
}

/* Of one core, since the last report. */
static void report(void)
{
    static int64_t at;
    static uint32_t busy, reading, drawing;
    const int64_t now = esp_timer_get_time();
    const uint32_t per_cent = (uint32_t)(now - at) / 100u + 1u;
    const uint32_t b = atomic_load(&d.worker.busy_us), r = d.files.reading_us;
    ESP_LOGI(TAG, "audio task %u%%, of it %u%% reading; drawing %u%% of the other core", (unsigned)((b - busy) / per_cent),
             (unsigned)((r - reading) / per_cent), (unsigned)((d.drawing_us - drawing) / per_cent));
    drawing = d.drawing_us;
    at = now;
    busy = b;
    reading = r;
    const size_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    ESP_LOGI(TAG, "free %u, least %u, largest %u; stack left main %u, audio %u; slowest read %u us; gaps %u",
             (unsigned)heap_caps_get_free_size(caps), (unsigned)heap_caps_get_minimum_free_size(caps),
             (unsigned)heap_caps_get_largest_free_block(caps), (unsigned)uxTaskGetStackHighWaterMark(NULL),
             (unsigned)uxTaskGetStackHighWaterMark(d.worker.task), (unsigned)d.files.slowest_us,
             (unsigned)adv_audio_gaps());
    uint32_t slept = 0u, before = 0u, after = 0u;
    (void)adv_store_load(STORE_SLEPT, &slept);
    (void)adv_store_load(STORE_BEFORE, &before);
    (void)adv_store_load(STORE_AFTER, &after);
    ESP_LOGI(TAG, "battery %u mV, %d per cent; last sleep %u s, %u to %u mV", adv_battery_mv(), (int)d.supply.percent,
             (unsigned)slept, (unsigned)before, (unsigned)after);
}

static void read_keys(void)
{
    adv_key_t k;
    while (adv_keyboard_next(&k)) {
        if (k.key == ADV_KEY_FN) {
            d.fn = k.down;
            continue;
        }
        if (!k.down) {
            if (k.key == d.held_char) d.held = 0u;
            continue;
        }
        const uint32_t key = key_of(k.key);
        d.held = repeats(key) ? key : 0u;
        d.held_char = k.key;
        d.repeat_at = now_ms() + REPEAT_AFTER;
        key_down(key);
    }
    if (d.held != 0u && now_ms() >= d.repeat_at) {
        d.repeat_at = now_ms() + REPEAT_EVERY;
        key_down(d.held);
    }
    /* The same keys over USB, for tests: R reports, P prints the picture,
     * G is G0, D and B are darker and brighter. */
    char c;
    while (usb_serial_jtag_read_bytes(&c, 1u, 0) == 1) {
        if (c == 'R') report();
#if ADV_MIRROR
        else if (c == 'S') go_to_sleep(5u);
#endif
        else if (c == 'P') adv_lcd_print();
        else if (c == 'G') key_down(KEY_SCREEN);
        else if (c == 'D' || c == 'B') key_down(c == 'B' ? KEY_BRIGHTER : KEY_DIMMER);
        else if (key_of(c) != 0u) key_down(key_of(c));
    }
}

/* ---- Applications on the card ---- */

typedef struct {
    char     (*names)[CART_NAME];
    uint32_t count;
} cart_list_t;

static bool list_cart(void *to, const char *name, bool is_dir)
{
    cart_list_t *l = (cart_list_t *)to;
    const size_t len = strlen(name);
    /* macOS leaves ._ files behind */
    if (is_dir || name[0] == '.' || len <= 5u || strcasecmp(name + len - 5u, ".cart") != 0) return true;
    if (len >= CART_NAME) {
        ESP_LOGW(TAG, "%s: name too long", name);
        return true;
    }
    if (l->count == CARTS) {
        ESP_LOGW(TAG, "more than %u applications, the rest is left out", (unsigned)CARTS);
        return false;
    }
    memcpy(l->names[l->count++], name, len + 1u);
    return true;
}

static int by_name(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

/* Once, when the card is there. Broken files are left out, built-in
 * applications and the first of two with the same ID win. */
static void look_for_carts(const char *dir)
{
    const int64_t from = now_ms();
    d.cart_files.root = dir;
    cart_list_t l = {calloc(CARTS, CART_NAME), 0u};
    if (!l.names) return;
    const cart_dir_api_t dirs = cart_esp32_dirs_interface(&d.cart_files);
    (void)dirs.scan(dirs.ctx, "", 0u, list_cart, &l); /* most cards have no such directory */
    qsort(l.names, l.count, CART_NAME, by_name);
    if (l.count != 0u) {
        const size_t icon = ICON_SIDE * ICON_SIDE / 2u;
        d.source.ext = (cart_ext_app_t *)calloc(l.count, sizeof(cart_ext_app_t));
        d.source.icons = (uint8_t *)malloc(l.count * icon); /* does without */
        d.source.icon_side = ICON_SIDE;
        d.source.cap = d.source.ext ? (uint16_t)l.count : 0u;
    }
    for (uint32_t i = 0u; i < l.count; ++i) {
        const cart_err_t err = cart_source_add_file(&d.source, &d.cart_loader, l.names[i], true);
        if (err != CART_OK) ESP_LOGW(TAG, "%s: not used, error %d", l.names[i], (int)err);
    }
    free(l.names);
    ESP_LOGI(TAG, "%u applications in %s, %u ms", d.source.count, dir, (unsigned)(now_ms() - from));
}

/* ---- Running ---- */

static void look_for_card(void)
{
    if (d.files.root || mod_disk_is_lent(&d.disk) || now_ms() < d.card_at) return;
    d.card_at = now_ms() + CARD_EVERY;
    const char *music;
    const adv_sd_t sd = adv_sd_mount(&music);
    if (sd != ADV_SD_READY) {
        static adv_sd_t told = ADV_SD_READY;
        if (sd == told) return;
        told = sd;
        if (sd == ADV_SD_NOT_FAT) {
            cart_ui_lvgl_notice(d.ui, "存储卡格式不支持", "卡要用 exFAT 或 FAT32 格式。请在电脑上备份后重新格式化。");
        } else {
            cart_ui_lvgl_notice(d.ui, "没有读到存储卡", "请把 microSD 卡重新插到底，或者换一张卡试试。");
        }
        return;
    }
    d.files.root = music;
    look_for_carts("/sd/apps");
    cart_ui_lvgl_notice(d.ui, NULL, NULL);
    /* The launcher counts when it starts. */
    if (d.source.count != 0u && strcmp(in_front(), HOME) == 0) (void)cart_host_request_switch(d.host, HOME, NULL, 0u);
}

static uint32_t sooner(uint32_t wait, int64_t at)
{
    const int64_t left = at - now_ms();
    return left <= 0 ? 0u : left < (int64_t)wait ? (uint32_t)left : wait;
}

static uint32_t step(void)
{
    bool more = false;
    if (d.stop == CART_STOP_NONE) {
        const cart_pump_result_t r = cart_host_pump(d.host, 50000u, 4000u);
        more = r.needs_more || r.waiting_load;
        d.stop = r.stop_reason;
        if (d.stop != CART_STOP_NONE) {
            ESP_LOGE(TAG, "stopped, reason %d", (int)d.stop);
            cart_ui_lvgl_notice(d.ui, "CartOS", "桌面无法运行，请重新开机。");
        }
    }
    const int64_t from = esp_timer_get_time();
    uint32_t wait = cart_ui_lvgl_tick(d.ui);
    d.drawing_us += (uint32_t)(esp_timer_get_time() - from);
    const uint32_t timer = mod_timer_tick(d.timer);
    if (timer < wait) wait = timer;
    const uint32_t settings = mod_settings_tick(d.settings);
    if (settings < wait) wait = settings;
    const uint32_t place = mod_audio_tick(d.audio);
    if (place < wait) wait = place;
    const uint32_t disk = mod_disk_tick(&d.disk, d.host);
    if (disk < wait) wait = disk;
    return more ? 0u : wait;
}

void app_main(void)
{
    const TaskHandle_t self = xTaskGetCurrentTaskHandle();
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&(usb_serial_jtag_driver_config_t){
        .tx_buffer_size = 1024u, .rx_buffer_size = 128u}));
    adv_lcd_init();
    const i2c_master_bus_handle_t bus = adv_i2c_init();
    (void)adv_keyboard_init(bus, self);
    (void)adv_audio_init(bus);
    adv_battery_init();

    cart_esp32_hal_init(&d.hal, self);
    cart_esp32_hal_init(&d.audio_hal, NULL);
    const cart_sys_hal_t sys = cart_esp32_hal_interface(&d.hal), audio_sys = cart_esp32_hal_interface(&d.audio_hal);
    adv_store_init();
    d.dark = true;
    cart_source_init(&d.source, &cart_ref_player_disk_apps, NULL, 0u);
    create_modules(&sys, &audio_sys);
    create_host(&sys);
    look_for_card();
    must(cart_esp32_worker_start(&d.worker, "audio", AUDIO_STACK, 10u, 1, mod_audio_work, d.audio), "audio task");
    must(cart_host_start(d.host, HOME, NULL, 0u), "start");

    bool shown = false;
    for (;;) {
        look_for_card();
        read_keys();
        uint32_t wait = step();
        if (!shown && wait != 0u) { /* not before there is a picture */
            shown = true;
            set_dark(false);
            report();
        }
        if (shown) wait = LV_MIN(wait, tick_power());
        if (now_ms() >= d.report_at) {
            d.report_at = now_ms() + REPORT_EVERY;
            report();
        }
        if (wait > 50u) wait = 50u; /* keys over USB, and a release that was missed */
        if (d.held != 0u) wait = sooner(wait, d.repeat_at);
        /* One tick at least: the idle task needs its turn. */
        (void)ulTaskNotifyTake(pdTRUE, wait != 0u ? pdMS_TO_TICKS(wait) : 1u);
    }
}
