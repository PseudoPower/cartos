/* The launcher and Settings on electronic paper, after a picture to judge the
 * panel by. Settings last until the power goes, there is no card and no sleep. */
#include "cart_eink.h"
#include "cart_esp32.h"
#include "cart_pixel_font.h"
#include "cart_profile.h"
#include "cart_ui_lvgl.h"
#include "launcher_manifest.h"
#include "mod_catalog.h"
#include "mod_keys.h"
#include "mod_settings.h"
#include "native_runner.h"
#include "paper_keys.h"
#include "settings_manifest.h"
#include "static_loader.h"

#include "bsp_power.h"
#include "esp_log.h"

#include <stdlib.h>

#define KIB(n)    ((uint32_t)(n) * 1024u)
#define HOME      "launcher"
#define CHART_MS  5000u

static const char TAG[] = "ref";

extern const cart_app_entry_t app_desktop;
extern const cart_app_entry_t app_settings;
static const cart_static_app_t apps[] = {
    {"launcher", launcher_name, &launcher_manifest, &app_desktop, false, NULL, NULL},
    {"settings", settings_name, &settings_manifest, &app_settings, true, settings_icon, NULL}
};
static const cart_registry_t registry = {apps, 2u};

static struct {
    cart_esp32_hal_t     hal, large, input_hal;
    cart_esp32_worker_t  refresh;
    cart_eink_t          eink;
    cart_eink_input_t    input;
    cart_ui_lvgl_t      *ui;
    mod_settings_t      *settings;
    mod_keys_t          *keys;
    cart_source_t        source;
    cart_native_runner_t runner;
    cart_static_loader_t loader;
    cart_service_t       service[3];
    cart_host_t         *host;
} d;

static void must(bool ok, const char *what)
{
    if (ok) return;
    ESP_LOGE(TAG, "%s failed", what);
    abort();
}

static void wake_host(void *task) { xTaskNotifyGive((TaskHandle_t)task); }
static void apply(void *ctx, uint32_t id, uint32_t value) { (void)ctx; (void)id; (void)value; }

static const char *scene(void *ctx) { (void)ctx; return cart_ui_lvgl_scene(d.ui); }

static void key_means(void *ctx, uint32_t action)
{
    (void)ctx;
    if (action == CART_ACTION_HOME) (void)cart_host_request_switch(d.host, HOME, NULL, 0u);
    if (action == CART_ACTION_NONE || action > CART_ACTION_SCENE_LAST) return; /* neither sound nor light */
    if ((action == CART_KEY_PREV || action == CART_KEY_NEXT) && cart_ui_lvgl_turn(d.ui, action == CART_KEY_NEXT ? 1 : -1)) return;
    const cart_event_t ev = {.type = CART_EV_KEY, .target_app_gen = cart_host_app_gen(d.host), .arg0 = action};
    if (ev.target_app_gen != 0u) (void)cart_post_event(d.host, &ev);
}

static void wait_for_panel(void)
{
    while (!cart_eink_ready(&d.eink)) (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
}

/* 16 steps of grey, and lines one to eight pixels apart. */
static void chart(const cart_panel_t *p)
{
    static uint8_t row[2048];
    must(p->width <= sizeof(row), "chart");
    for (uint32_t y = 0u; y < p->height; ++y) {
        for (uint32_t x = 0u; x < p->width; ++x) {
            const uint32_t step = x * 16u / p->width, gap = x * 8u / p->width + 1u;
            const uint32_t edge = x == 0u || y == 0u || x + 1u == p->width || y + 1u == p->height;
            row[x] = (uint8_t)(edge ? 0u : y < p->height / 2u ? step * 17u : y / gap % 2u ? 255u : 0u);
        }
        p->flush(p->ctx, 0u, (uint16_t)y, p->width, 1u, row, p->width, y + 1u == p->height, CART_REFRESH_FULL);
    }
}

static void init_board(TaskHandle_t self)
{
    bsp_power_t *power = bsp_power_get();
    must(!power || power->ops->boot_prepare(power->ctx) == BSP_OK, "power");
    must(bsp_board_init() == BSP_OK, "board");
    const bsp_board_profile_t *board = bsp_board_get_profile();
    const bsp_display_t *display = bsp_display_get();
    must(display->ops->init(display->ctx) == BSP_OK, "display");

    cart_esp32_hal_init(&d.hal, self);
    cart_esp32_hal_init(&d.large, NULL);
    d.large.psram_from = 1u;
    cart_esp32_hal_init(&d.input_hal, self);
    const cart_eink_cfg_t eink = {
        .sys = cart_esp32_hal_interface(&d.large), .board = board, .display = display,
        .work = {cart_esp32_worker_notify, &d.refresh}, .done = {wake_host, self}, .clear_every = 10u
    };
    must(cart_eink_init(&d.eink, &eink) == CART_OK, "panel");
    must(cart_esp32_worker_start(&d.refresh, "refresh", KIB(6), 4u, tskNO_AFFINITY, cart_eink_work, &d.eink) == CART_OK,
         "refresh task");

    const cart_sys_hal_t sys = cart_esp32_hal_interface(&d.input_hal);
    cart_eink_input_init(&d.input, &sys, board);
    const bsp_input_t *input = bsp_input_get();
    must(input->ops->init(input->ctx, cart_eink_input_put, &d.input) == BSP_OK, "input");
    ESP_LOGI(TAG, "%s, %u x %u", board->board_id, board->panel.width, board->panel.height);
}

static void start(const cart_panel_t *panel)
{
    const cart_sys_hal_t sys = cart_esp32_hal_interface(&d.hal), large = cart_esp32_hal_interface(&d.large);
    cart_source_init(&d.source, &registry, NULL, 0u);
    const cart_ui_lvgl_cfg_t ui = {
        .sys = large, .panel = *panel, .fallback = &cart_pixel_12, .icons = cart_source_icons(&d.source)
    };
    must(cart_ui_lvgl_create(&ui, &d.ui) == CART_OK, "interface");
    const mod_settings_cfg_t settings = {
        .sys = &sys, .apply = apply, .offered = 1u << CART_SETTING_SCREEN_OFF | 1u << CART_SETTING_SLEEP
    };
    must(mod_settings_create(&settings, &d.settings) == CART_OK, "settings");
    const mod_keys_cfg_t keys = {
        .sys = &sys, .device = &paper_keys, .missing = paper_keys_missing(bsp_board_get_profile()->key_mask),
        .scene = scene, .act = key_means
    };
    must(mod_keys_create(&keys, &d.keys) == CART_OK, "keys");

    cart_native_runner_init(&d.runner, &large, &registry);
    cart_static_loader_init(&d.loader, &registry);
    cart_host_cfg_t cfg = {
        .sys = sys, .mode = CART_HOST_MODE_LAUNCHER, .home_app_id = HOME, .fallback_app_id = HOME,
        .supported_abi_ver = CART_GUEST_ABI_VERSION, .memory = cart_profile_standard.memory,
        .max_app_ram_bytes = KIB(64), .max_app_image_bytes = KIB(64),
        .event_exec_timeout_ms = 1000u, .event_wall_timeout_ms = 10000u,
        .pause_budget_insns = 20000u, .pause_wall_timeout_ms = 500u
    };
    cfg.runners[CART_ARCH_NATIVE] = cart_native_runner_interface(&d.runner);
    cfg.loader = cart_static_loader_interface(&d.loader);
    d.host = cart_host_create(&cfg);
    must(d.host != NULL, "host");
    d.service[0] = cart_ui_lvgl_service(d.ui);
    d.service[1] = mod_settings_service(d.settings);
    d.service[2] = cart_mod_catalog_source_service(&d.source);
    for (uint32_t i = 0u; i < 3u; ++i) must(cart_register_service(d.host, &d.service[i], NULL) == CART_OK, "service");
    must(cart_host_start(d.host, HOME, NULL, 0u) == CART_OK, "start");
}

/* Milliseconds until a key that is held means something. */
static uint32_t read_input(void)
{
    cart_eink_event_t e;
    while (cart_eink_input_take(&d.input, &e)) {
        cart_eink_used(&d.eink);
        if (e.touch) {
            cart_ui_lvgl_pointer(d.ui, e.x, e.y, e.pressed);
            continue;
        }
        if (e.key == BSP_KEY_POWER) continue; /* nothing sleeps here */
        if (e.pressed) mod_keys_down(d.keys, (uint16_t)e.key, e.at_us);
        else mod_keys_up(d.keys, (uint16_t)e.key, e.at_us);
    }
    return mod_keys_tick(d.keys);
}

void app_main(void)
{
    const TaskHandle_t self = xTaskGetCurrentTaskHandle();
    init_board(self);
    const cart_panel_t panel = cart_eink_panel(&d.eink, CART_UI_CAP_GRAY | CART_UI_CAP_SLOW);
    chart(&panel);
    wait_for_panel();
    vTaskDelay(pdMS_TO_TICKS(CHART_MS));
    start(&panel);
    bool running = true;
    for (;;) {
        const uint32_t held = read_input();
        uint32_t wait = CART_UI_LVGL_IDLE;
        if (running) {
            const cart_pump_result_t r = cart_host_pump(d.host, 50000u, 4000u);
            if (r.needs_more || r.waiting_load) wait = 0u;
            running = r.stop_reason == CART_STOP_NONE;
            if (!running) {
                ESP_LOGE(TAG, "stopped, reason %d", (int)r.stop_reason);
                wait_for_panel();
                (void)cart_eink_show(&d.eink, NULL, 0u, 0u);
            }
        }
        if (running && cart_eink_ready(&d.eink)) {
            cart_eink_policy(&d.eink, cart_ui_lvgl_clear_every(d.ui));
            const uint32_t ui = cart_ui_lvgl_tick(d.ui);
            if (ui < wait) wait = ui;
        }
        const uint32_t settings = mod_settings_tick(d.settings);
        if (settings < wait) wait = settings;
        if (held < wait) wait = held;
        if (wait > 1000u) wait = 1000u;
        (void)ulTaskNotifyTake(pdTRUE, wait != 0u ? pdMS_TO_TICKS(wait) + 1u : 1u);
    }
}
