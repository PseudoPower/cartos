/* A music player: launcher and Music on ui_lvgl, sound, a card with MP3 files.
 * The main task runs CartOS, draws and reads the keyboard, one worker decodes. */
#include "board.h"

#include "cart_audio_v1.h"
#include "cart_esp32.h"
#include "cart_pixel_font.h"
#include "cart_profile.h"
#include "cart_ui_lvgl.h"
#include "mod_audio.h"
#include "mod_catalog.h"
#include "mod_library.h"
#include "mod_timer.h"
#include "native_runner.h"
#include "ref_apps.h"
#include "static_loader.h"

#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include <string.h>

#define KIB(n)        ((uint32_t)(n) * 1024u)
#define HOME          "launcher"
#define SERVICES      4u
#define AUDIO_BYTES   KIB(40)
#define LIBRARY_BYTES KIB(12)
#define AUDIO_STACK   KIB(24)
#define VOLUME_STEP   10u
#define REPEAT_AFTER  400 /* ms */
#define REPEAT_EVERY  120
#define DARK_AFTER    30000
#define REPORT_EVERY  10000
#define CARD_EVERY    1000

/* What the keys mean to the host itself, next to CART_KEY_*. */
enum { KEY_HOME = 100, KEY_VOLUME_UP, KEY_VOLUME_DOWN };

static const char TAG[] = "player";

static struct {
    cart_esp32_hal_t     hal, audio_hal;
    cart_esp32_files_t   files;
    cart_esp32_worker_t  worker;
    cart_ui_lvgl_t      *ui;
    mod_audio_t         *audio;
    mod_library_t       *library;
    mod_timer_t         *timer;
    cart_native_runner_t runner;
    cart_static_loader_t loader;
    cart_source_t        source;
    cart_service_t       catalog;
    cart_service_t       service[SERVICES]; /* audio last */
    cart_host_t         *host;
    cart_stop_reason_t   stop;
    uint32_t             held;      /* key that repeats, 0 = none */
    char                 held_char;
    int64_t              repeat_at; /* ms, like all of these */
    int64_t              dark_at;
    int64_t              report_at;
    int64_t              card_at;
    bool                 dark;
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

/* The names of the files on a card are nobody's business but the player's. */
static bool authorize(void *ctx, const char *app_id, const char *service, uint16_t version)
{
    (void)ctx;
    (void)version;
    return strcmp(service, CART_LIBRARY_SERVICE) != 0 || strcmp(app_id, "music") == 0;
}

static void create_modules(const cart_sys_hal_t *sys, const cart_sys_hal_t *audio_sys)
{
    const cart_ui_lvgl_cfg_t ui = {
        .sys = *sys, .panel = adv_lcd_panel((uint32_t)CART_UI_CAP_KEYS | (uint32_t)CART_UI_CAP_GRAY),
        .fallback = &cart_pixel_12, .app_bytes = cart_profile_player.services[0].memory.max_app_bytes
    };
    must(cart_ui_lvgl_create(&ui, &d.ui), "interface");
    const mod_audio_cfg_t audio = {
        .sys = audio_sys, .files = cart_esp32_files_interface(&d.files), .pcm = adv_audio_pcm(),
        .notify = {cart_esp32_worker_notify, &d.worker}, .volume = 50u, .bytes = AUDIO_BYTES, .queue_ms = 100u
    };
    must(mod_audio_create(&audio, &d.audio), "audio");
    const mod_library_cfg_t library = {
        .sys = sys, .dirs = cart_esp32_dirs_interface(&d.files), .bytes = LIBRARY_BYTES
    };
    must(mod_library_create(&library, &d.library), "library");
    must(mod_timer_create(sys, &d.timer), "timer");
}

static void create_host(const cart_sys_hal_t *sys)
{
    const cart_registry_t *apps = &cart_ref_player_apps;
    cart_source_init(&d.source, apps, NULL, 0u);
    cart_native_runner_init(&d.runner, sys, apps);
    cart_static_loader_init(&d.loader, apps);
    cart_host_cfg_t cfg = {
        .sys = *sys, .mode = CART_HOST_MODE_LAUNCHER, .home_app_id = HOME, .fallback_app_id = HOME,
        .supported_abi_ver = CART_GUEST_ABI_VERSION, .memory = cart_profile_player.memory,
        .authorize_svc = authorize,
        /* Listing a large folder from a slow card is one event. */
        .event_exec_timeout_ms = 5000u, .event_wall_timeout_ms = 10000u,
        .pause_budget_insns = 20000u, .pause_wall_timeout_ms = 500u, .log_fn = log_line
    };
    cfg.runners[CART_ARCH_NATIVE] = cart_native_runner_interface(&d.runner);
    cfg.loader = cart_static_loader_interface(&d.loader);
    d.host = cart_host_create(&cfg);
    if (!d.host) must(CART_ERR_NOMEM, "host");
    d.catalog = cart_mod_catalog_source_service(&d.source);
    must(cart_register_service(d.host, &d.catalog, NULL), "catalog");
    const cart_service_t impls[SERVICES] = {
        cart_ui_lvgl_service(d.ui), mod_timer_service(d.timer), mod_library_service(d.library),
        mod_audio_service(d.audio)
    };
    must(cart_profile_assemble(d.host, &cart_profile_player, impls, SERVICES, d.service, SERVICES, NULL), "services");
}

/* ---- Keys ---- */

/* Works in every application, and tells the one in front. */
static void change_volume(bool up)
{
    const cart_service_t *s = &d.service[SERVICES - 1u];
    cart_mem_account_t account = {0};
    cart_audio_state_t a;
    uint8_t resp[CART_AUDIO_STATE_SIZE], req[4];
    size_t len = sizeof(resp);
    if (s->call_sync(s->ctx, d.host, account, CART_AUDIO_OP_GET_STATE, NULL, 0u, resp, &len) != CART_OK ||
        !cart_audio_state_decode(resp, len, &a)) {
        return;
    }
    const uint32_t v = a.volume;
    a.volume = (uint8_t)(up ? (v + VOLUME_STEP < 100u ? v + VOLUME_STEP : 100u)
                            : v > VOLUME_STEP ? v - VOLUME_STEP : 0u);
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_audio_volume_encode(&w, a.volume);
    len = 0u;
    if (s->call_sync(s->ctx, d.host, account, CART_AUDIO_OP_SET_VOLUME, req, w.len, NULL, &len) != CART_OK ||
        cart_bind_service(d.host, CART_AUDIO_SERVICE, CART_AUDIO_VERSION, &account.svc_id) != CART_OK) {
        return;
    }
    const cart_event_t ev = cart_audio_event_encode(CART_AUDIO_EV_PROGRESS, &a, account.svc_id);
    (void)cart_post_event(d.host, &ev);
}

static bool at_home(void)
{
    for (uint32_t i = 0u; i < CART_STATIC_LOADER_SLOTS; ++i) {
        if (d.loader.slots[i].load_id != 0u && d.loader.slots[i].body) {
            return strcmp(d.loader.slots[i].app->id, HOME) == 0;
        }
    }
    return false;
}

static void act(uint32_t key)
{
    if (d.stop != CART_STOP_NONE) return;
    if (key == KEY_HOME) {
        /* Busy means a switch is under way; the next press will do. */
        if (!at_home()) (void)cart_host_request_switch(d.host, HOME, NULL, 0u);
    } else if (key == KEY_VOLUME_UP || key == KEY_VOLUME_DOWN) {
        change_volume(key == KEY_VOLUME_UP);
    } else if (!cart_ui_lvgl_key(d.ui, key)) {
        const cart_event_t ev = {.type = CART_EV_KEY, .target_app_gen = cart_host_app_gen(d.host), .arg0 = key};
        if (ev.target_app_gen != 0u) (void)cart_post_event(d.host, &ev);
    }
}

/* The arrows are printed on ; , . and /. */
static uint32_t key_of(char c)
{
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
    case '-': return KEY_VOLUME_DOWN;
    case '=': return KEY_VOLUME_UP;
    case 'h': return KEY_HOME;
    default:  return 0u;
    }
}

static bool repeats(uint32_t key)
{
    return key == CART_KEY_UP || key == CART_KEY_DOWN || key == CART_KEY_LEFT || key == CART_KEY_RIGHT ||
           key == KEY_VOLUME_UP || key == KEY_VOLUME_DOWN;
}

/* True if the key only woke the screen. */
static bool light_up(void)
{
    d.dark_at = now_ms() + DARK_AFTER;
    if (!d.dark) return false;
    d.dark = false;
    adv_lcd_light(true);
    return true;
}

/* Of one core, since the last report. */
static void report(void)
{
    static int64_t at;
    static uint32_t busy, reading;
    const int64_t now = esp_timer_get_time();
    const uint32_t per_cent = (uint32_t)(now - at) / 100u + 1u;
    const uint32_t b = atomic_load(&d.worker.busy_us), r = d.files.reading_us;
    ESP_LOGI(TAG, "audio task %u%%, of it %u%% reading", (unsigned)((b - busy) / per_cent),
             (unsigned)((r - reading) / per_cent));
    at = now;
    busy = b;
    reading = r;
    const size_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    ESP_LOGI(TAG, "free %u, least %u, largest %u; stack left main %u, audio %u; slowest read %u us; gaps %u",
             (unsigned)heap_caps_get_free_size(caps), (unsigned)heap_caps_get_minimum_free_size(caps),
             (unsigned)heap_caps_get_largest_free_block(caps), (unsigned)uxTaskGetStackHighWaterMark(NULL),
             (unsigned)uxTaskGetStackHighWaterMark(d.worker.task), (unsigned)d.files.slowest_us,
             (unsigned)adv_audio_gaps());
}

static void read_keys(void)
{
    adv_key_t k;
    while (adv_keyboard_next(&k)) {
        if (!k.down) {
            if (k.key == d.held_char) d.held = 0u;
            continue;
        }
        const uint32_t key = key_of(k.key);
        d.held = repeats(key) ? key : 0u;
        d.held_char = k.key;
        d.repeat_at = now_ms() + REPEAT_AFTER;
        if (light_up()) d.held = 0u;
        else if (key != 0u) act(key);
    }
    if (d.held != 0u && now_ms() >= d.repeat_at) {
        d.repeat_at = now_ms() + REPEAT_EVERY;
        (void)light_up();
        act(d.held);
    }
    /* The same keys over USB, for tests: R reports, P prints the picture. */
    char c;
    while (usb_serial_jtag_read_bytes(&c, 1u, 0) == 1) {
        if (c == 'R') report();
        else if (c == 'P') adv_lcd_print();
        else if (key_of(c) != 0u && !light_up()) act(key_of(c));
    }
}

/* ---- Running ---- */

static void look_for_card(void)
{
    if (d.files.root || now_ms() < d.card_at) return;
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
    cart_ui_lvgl_notice(d.ui, NULL, NULL);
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
    uint32_t wait = cart_ui_lvgl_tick(d.ui);
    const uint32_t timer = mod_timer_tick(d.timer);
    if (timer < wait) wait = timer;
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

    cart_esp32_hal_init(&d.hal, self);
    cart_esp32_hal_init(&d.audio_hal, NULL);
    const cart_sys_hal_t sys = cart_esp32_hal_interface(&d.hal), audio_sys = cart_esp32_hal_interface(&d.audio_hal);
    create_modules(&sys, &audio_sys);
    create_host(&sys);
    look_for_card();
    must(cart_esp32_worker_start(&d.worker, "audio", AUDIO_STACK, 10u, 1, mod_audio_work, d.audio), "audio task");
    must(cart_host_start(d.host, HOME, NULL, 0u), "start");

    d.dark = true;
    bool shown = false;
    for (;;) {
        look_for_card();
        read_keys();
        uint32_t wait = step();
        if (!shown && wait != 0u) { /* not before there is a picture */
            shown = true;
            (void)light_up();
            report();
        }
        if (shown && !d.dark && now_ms() >= d.dark_at) {
            d.dark = true;
            adv_lcd_light(false);
        }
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
