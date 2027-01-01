#include "board.h"

#include "driver/gpio.h"
#include "esp_log.h"

#include <stdatomic.h>

#define PIN_SDA 8
#define PIN_SCL 9
#define PIN_INT 11
#define PIN_G0  0
#define ADDRESS 0x34

enum { REG_CFG = 0x01, REG_INT_STAT = 0x02, REG_KEY_EVENT = 0x04, REG_KP_GPIO_1 = 0x1D };

static i2c_master_dev_handle_t chip;
static atomic_bool             g0; /* went down, not fetched yet */

/* As printed, 4 rows of 14. */
static const char keys[4][15] = {
    "`1234567890-=\b",
    "\tqwertyuiop[]\\",
    "\x02\x01" "asdfghjkl;'\n",
    "\x01\x01\x01" "zxcvbnm,./ "
};

static bool put(uint8_t reg, uint8_t value)
{
    return i2c_master_transmit(chip, (const uint8_t[]){reg, value}, 2u, 50) == ESP_OK;
}

static bool get(uint8_t reg, uint8_t *value)
{
    return i2c_master_transmit_receive(chip, &reg, 1u, value, 1u, 50) == ESP_OK;
}

i2c_master_bus_handle_t adv_i2c_init(void)
{
    const i2c_master_bus_config_t cfg = {
        .i2c_port = I2C_NUM_1, .sda_io_num = PIN_SDA, .scl_io_num = PIN_SCL, .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7u, .flags.enable_internal_pullup = true
    };
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&cfg, &bus));
    return bus;
}

static void IRAM_ATTR pressed(void *task)
{
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR((TaskHandle_t)task, &woken);
    portYIELD_FROM_ISR(woken);
}

static void IRAM_ATTR g0_pressed(void *task)
{
    atomic_store(&g0, true);
    pressed(task);
}

bool adv_keyboard_init(i2c_master_bus_handle_t bus, TaskHandle_t wake)
{
    ESP_ERROR_CHECK(gpio_install_isr_service(0));
    ESP_ERROR_CHECK(gpio_config(&(gpio_config_t){
        .pin_bit_mask = 1ULL << PIN_G0, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_NEGEDGE}));
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_G0, g0_pressed, wake));
    const i2c_device_config_t dev = {.device_address = ADDRESS, .scl_speed_hz = 400000u};
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev, &chip));
    /* 7 rows and 8 columns are the matrix, everything else stays an idle input. */
    bool ok = put(REG_KP_GPIO_1, 0x7F) && put(REG_KP_GPIO_1 + 1, 0xFF) && put(REG_KP_GPIO_1 + 2, 0x00);
    uint8_t old = 1u;
    for (int i = 0; ok && old != 0u && i < 16; ++i) ok = get(REG_KEY_EVENT, &old);
    ok = ok && put(REG_INT_STAT, 0x1F) && put(REG_CFG, 0x01);
    if (!ok) {
        ESP_LOGE("keyboard", "no answer");
        return false;
    }
    const gpio_config_t pin = {
        .pin_bit_mask = 1ULL << PIN_INT, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_NEGEDGE
    };
    ESP_ERROR_CHECK(gpio_config(&pin));
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_INT, pressed, wake));
    return true;
}

void adv_keyboard_sleep(bool on)
{
    static const gpio_num_t pins[] = {PIN_INT, PIN_G0};
    for (size_t i = 0; i < 2u; ++i) {
        if (on) {
            /* Waking needs a level, which as an interrupt would never end. */
            ESP_ERROR_CHECK(gpio_intr_disable(pins[i]));
            ESP_ERROR_CHECK(gpio_wakeup_enable(pins[i], GPIO_INTR_LOW_LEVEL));
        } else {
            ESP_ERROR_CHECK(gpio_wakeup_disable(pins[i]));
            ESP_ERROR_CHECK(gpio_set_intr_type(pins[i], GPIO_INTR_NEGEDGE));
            ESP_ERROR_CHECK(gpio_intr_enable(pins[i]));
        }
    }
    if (on) return;
    atomic_store(&g0, true); /* fetched below, so that its release counts as bouncing */
    adv_key_t k;
    while (adv_keyboard_next(&k)) {}
}

bool adv_keyboard_next(adv_key_t *out)
{
    if (atomic_exchange(&g0, false)) {
        static TickType_t last;
        const TickType_t now = xTaskGetTickCount();
        const bool bounced = now - last < pdMS_TO_TICKS(250); /* so does the release */
        last = now;
        if (!bounced) {
            *out = (adv_key_t){.key = ADV_KEY_G0, .down = true};
            return true;
        }
    }
    /* Low as long as there is something to fetch. */
    while (gpio_get_level(PIN_INT) == 0) {
        uint8_t e = 0u;
        if (!get(REG_KEY_EVENT, &e)) return false;
        if (e == 0u) {
            if (!put(REG_INT_STAT, 0x1F)) return false;
            continue;
        }
        const unsigned at = (e & 0x7Fu) - 1u;
        const unsigned row = at / 10u, col = at % 10u;
        if (at > 0x7Eu || row > 6u || col > 7u) continue;
        out->key = keys[col % 4u][row * 2u + col / 4u];
        out->down = (e & 0x80u) != 0u;
        return true;
    }
    return false;
}
