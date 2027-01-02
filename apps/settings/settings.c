/* What a person chooses for the whole device, one line each. The host puts it
 * into effect at once and keeps it. Wi-Fi and the keys have pages of their own. An
 * application can start with the latter: "keys", or "keys SCENE". */
#include "cart_settings_v1.h"
#include "cart_text.h"
#include "cart_ui.h"
#include "keys_page.h"
#include "wifi_page.h"

#define ROWS 7u

typedef struct {
    uint16_t    settings;
    uint32_t    screen, row[ROWS]; /* 0 = this device has no such thing */
    uint32_t    network, buttons;  /* the lines for Wi-Fi and the keys, 0 likewise */
    cart_ui_t   ui;
    wifi_page_t wifi;
    keys_page_t keys;
    char        line[24];
    uint8_t     batch[2048];
} state_t;

static const struct {
    uint32_t id;
    char     name[16];
} rows[ROWS] = {
    {CART_SETTING_HAPTIC, "按键震动"}, /* below the line for the keys */
    {CART_SETTING_VOLUME, "音量"}, {CART_SETTING_BRIGHTNESS, "屏幕亮度"}, {CART_SETTING_LIGHT, "前光亮度"},
    {CART_SETTING_WARMTH, "前光冷暖"}, {CART_SETTING_SCREEN_OFF, "自动关屏"}, {CART_SETTING_SLEEP, "自动休眠"}
};

static cart_err_t ask(const state_t *s, uint16_t op, uint32_t id, int32_t way, uint32_t *out)
{
    uint8_t req[CART_SETTINGS_STEP_SIZE], resp[CART_SETTINGS_VALUE_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    if (op == CART_SETTINGS_OP_STEP) cart_settings_step_encode(&w, id, way);
    else cart_wr_u32(&w, id);
    size_t len = sizeof(resp);
    const cart_err_t err = cart_svc_call(s->settings, op, req, w.len, resp, &len);
    if (err != CART_OK) return err;
    return len <= sizeof(resp) && cart_settings_u32_decode(resp, len, out) ? CART_OK : CART_ERR_FAULT;
}

static void show(state_t *s, uint32_t row, uint32_t value)
{
    cart_text_t t = cart_text(s->line, sizeof(s->line));
    const uint32_t id = rows[row].id;
    if (id == CART_SETTING_HAPTIC) {
        static const char level[][4] = {"关", "弱", "中", "强"};
        cart_text_add(&t, level[value & 3u]);
    } else if (id == CART_SETTING_LIGHT && value == 0u) {
        cart_text_add(&t, "关");
    } else if (id == CART_SETTING_WARMTH && value % 100u == 0u) {
        cart_text_add(&t, value == 0u ? "冷光" : "暖光");
    } else if (id != CART_SETTING_SCREEN_OFF && id != CART_SETTING_SLEEP) {
        if (id == CART_SETTING_WARMTH) cart_text_add(&t, "暖 ");
        cart_text_u32(&t, value);
        cart_text_add(&t, "%");
    } else if (value == 0u) {
        cart_text_add(&t, "从不");
    } else {
        cart_text_u32(&t, value % 60u == 0u ? value / 60u : value);
        cart_text_add(&t, value % 60u == 0u ? " 分钟" : " 秒");
    }
    cart_ui_text(&s->ui, s->row[row], CART_UI_PROP_DETAIL, s->line);
}

static void add_key(cart_ui_t *ui, uint32_t bar, const char *text, uint32_t key)
{
    const uint32_t id = cart_ui_add(ui, CART_UI_ROW_BTN, bar);
    cart_ui_text(ui, id, CART_UI_PROP_TEXT, text);
    cart_ui_set(ui, id, CART_UI_PROP_KEY, key);
}

/* In place of the Screen old. */
static cart_err_t show_all(state_t *s, uint32_t old)
{
    cart_ui_t *ui = &s->ui;
    cart_ui_metrics_t m;
    cart_err_t err = cart_ui_metrics(ui, &m);
    if (err != CART_OK) return err;
    if (old != 0u) cart_ui_remove(ui, old);
    const uint32_t screen = s->screen = cart_ui_add(ui, CART_UI_SCREEN, 0u);
    cart_ui_text(ui, cart_ui_add(ui, CART_UI_TOP_BAR, screen), CART_UI_PROP_TEXT, "设置");
    const uint32_t body = cart_ui_add(ui, CART_UI_COLUMN, screen);
    cart_ui_set(ui, body, CART_UI_PROP_WEIGHT, 1u);
    if (s->wifi.svc != 0u) {
        err = wifi_page_look(&s->wifi);
        if (err != CART_OK) return err;
        s->network = cart_ui_add(ui, CART_UI_ROW_BTN, body);
        cart_ui_text(ui, s->network, CART_UI_PROP_TEXT, "Wi-Fi");
        cart_ui_text(ui, s->network, CART_UI_PROP_DETAIL, wifi_page_line(&s->wifi));
    }
    if (s->keys.svc != 0u) {
        s->buttons = cart_ui_add(ui, CART_UI_ROW_BTN, body);
        cart_ui_text(ui, s->buttons, CART_UI_PROP_TEXT, "按键");
    }
    for (uint32_t i = 0u; i < ROWS; ++i) {
        uint32_t value = 0u;
        err = ask(s, CART_SETTINGS_OP_GET, rows[i].id, 0, &value);
        if (err == CART_ERR_NOT_FOUND) continue;
        if (err != CART_OK) return err;
        s->row[i] = cart_ui_add(ui, CART_UI_STEP_ROW, body);
        cart_ui_text(ui, s->row[i], CART_UI_PROP_TEXT, rows[i].name);
        show(s, i, value);
    }
    const uint32_t bar = cart_ui_add(ui, CART_UI_KEY_BAR, screen);
    add_key(ui, bar, "返回", CART_KEY_BACK);
    if ((m.caps & (uint32_t)CART_UI_CAP_KEYS) != 0u) { /* a finger has buttons beside each value */
        add_key(ui, bar, "上一项", CART_KEY_UP);
        add_key(ui, bar, "下一项", CART_KEY_DOWN);
        add_key(ui, bar, "减小", CART_KEY_LEFT);
        add_key(ui, bar, "增大", CART_KEY_RIGHT);
    }
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

/* False if the start was not for the keys. */
static bool for_keys(const state_t *s, const cart_event_t *ev, char scene[CART_SCENE_ID_MAX])
{
    const size_t n = sizeof(CART_KEYS_SERVICE) - 1u, len = ev->payload_len;
    memset(scene, 0, CART_SCENE_ID_MAX);
    if (s->keys.svc == 0u || len < n || memcmp(ev->payload, CART_KEYS_SERVICE, n) != 0) return false;
    if (len > n + 1u && ev->payload[n] == ' ' && len - n - 1u < CART_SCENE_ID_MAX) memcpy(scene, ev->payload + n + 1u, len - n - 1u);
    return true;
}

static cart_err_t start(state_t *s, const cart_event_t *ev)
{
    char scene[CART_SCENE_ID_MAX];
    uint16_t ui_svc = 0u;
    cart_err_t err = cart_svc_bind(CART_UI_SERVICE, CART_UI_VERSION, &ui_svc);
    if (err == CART_OK) err = cart_svc_bind(CART_SETTINGS_SERVICE, CART_SETTINGS_VERSION, &s->settings);
    if (err != CART_OK) return err;
    if (cart_svc_bind(CART_WIFI_SERVICE, CART_WIFI_VERSION, &s->wifi.svc) != CART_OK) s->wifi.svc = 0u;
    if (cart_svc_bind(CART_KEYS_SERVICE, CART_KEYS_VERSION, &s->keys.svc) != CART_OK) s->keys.svc = 0u;
    cart_ui_init(&s->ui, ui_svc, s->batch, sizeof(s->batch));
    return for_keys(s, ev, scene) ? keys_page_open(&s->keys, &s->ui, 0u, scene) : show_all(s, 0u);
}

static cart_err_t step(state_t *s, const cart_ui_event_t *e)
{
    if (e->kind != CART_UI_EV_STEP && e->kind != CART_UI_EV_CLICK) return CART_OK;
    if (e->node_id != 0u && e->node_id == s->network) return wifi_page_open(&s->wifi, &s->ui, s->screen);
    if (e->node_id != 0u && e->node_id == s->buttons) return keys_page_open(&s->keys, &s->ui, s->screen, "");
    for (uint32_t i = 0u; i < ROWS; ++i) { /* the new value comes back as an event */
        uint32_t value;
        if (e->node_id == s->row[i]) return ask(s, CART_SETTINGS_OP_STEP, rows[i].id, e->value < 0 ? -1 : 1, &value);
    }
    return CART_OK;
}

static cart_err_t changed(state_t *s, uint32_t id, uint32_t value)
{
    for (uint32_t i = 0u; i < ROWS; ++i) {
        if (rows[i].id == id && s->row[i] != 0u) show(s, i, value);
    }
    return cart_ui_commit(&s->ui, CART_REFRESH_FAST);
}

static cart_err_t wifi_event(state_t *s, const cart_event_t *ev)
{
    const bool open = s->wifi.page != 0u;
    bool done = false;
    const cart_err_t err = wifi_page_event(&s->wifi, &s->ui, ev, &done);
    if (err != CART_OK || (open && !done)) return err;
    if (done) return show_all(s, s->wifi.screen);
    if (s->keys.page != 0u) return CART_OK; /* what is under way goes on behind it */
    cart_ui_text(&s->ui, s->network, CART_UI_PROP_DETAIL, wifi_page_line(&s->wifi));
    return cart_ui_commit(&s->ui, CART_REFRESH_AUTO);
}

static cart_err_t keys_event(state_t *s, const cart_event_t *ev)
{
    bool done = false;
    const cart_err_t err = keys_page_event(&s->keys, &s->ui, ev, &done);
    return err == CART_OK && done ? show_all(s, s->keys.screen) : err;
}

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev) return CART_APP_WAIT;
    cart_err_t err = CART_OK;
    cart_ui_event_t e;
    uint32_t id, value;
    const bool wifi = s->wifi.svc != 0u &&
                      (s->wifi.page != 0u || ev->type == CART_EV_ASYNC_DONE || cart_wifi_event_decode(ev, s->wifi.svc));
    if (ev->type == CART_EV_APP_START) err = start(s, ev);
    else if (wifi) err = wifi_event(s, ev);
    else if (s->keys.page != 0u) err = keys_event(s, ev);
    else if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_BACK) return CART_APP_EXIT;
    else if (cart_settings_event_decode(ev, s->settings, &id, &value)) err = changed(s, id, value);
    else if (cart_ui_event_decode(ev, s->ui.svc_id, &e)) err = step(s, &e);
    return err == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
}

const cart_app_entry_t app_settings = {sizeof(state_t), on_event};
