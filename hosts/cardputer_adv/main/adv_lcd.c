#include "board.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "freertos/semphr.h"

#include <stdio.h>
#include <string.h>

#define PIN_SCLK  36
#define PIN_MOSI  35
#define PIN_DC    34
#define PIN_CS    37
#define PIN_RST   33
#define PIN_LIGHT 38
#define ROWS      16 /* per buffer */
#define BUFFERS   2

static esp_lcd_panel_handle_t lcd;
static SemaphoreHandle_t      room; /* buffers not being sent */
static uint16_t              *buffer[BUFFERS];
static unsigned               turn;
static uint16_t               colour[256]; /* grey to RGB565, high byte first */
#if ADV_MIRROR
static uint8_t mirror[ADV_HEIGHT][ADV_WIDTH / 8];
#endif

static bool IRAM_ATTR sent(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *e, void *ctx)
{
    (void)io;
    (void)e;
    (void)ctx;
    BaseType_t woken = pdFALSE;
    (void)xSemaphoreGiveFromISR(room, &woken);
    return woken == pdTRUE;
}

void adv_lcd_init(void)
{
    ESP_ERROR_CHECK(gpio_config(&(gpio_config_t){.pin_bit_mask = 1ULL << PIN_LIGHT, .mode = GPIO_MODE_OUTPUT}));
    adv_lcd_light(false);
    const size_t bytes = ADV_WIDTH * ROWS * sizeof(uint16_t);
    const spi_bus_config_t bus = {
        .sclk_io_num = PIN_SCLK, .mosi_io_num = PIN_MOSI, .miso_io_num = -1,
        .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = (int)bytes
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO));
    room = xSemaphoreCreateCounting(BUFFERS, BUFFERS);
    const esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = PIN_CS, .dc_gpio_num = PIN_DC, .pclk_hz = 40000000, .trans_queue_depth = BUFFERS,
        .lcd_cmd_bits = 8, .lcd_param_bits = 8, .on_color_trans_done = sent
    };
    esp_lcd_panel_io_handle_t io;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI3_HOST, &io_cfg, &io));
    const esp_lcd_panel_dev_config_t cfg = {
        .reset_gpio_num = PIN_RST, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB, .bits_per_pixel = 16
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &cfg, &lcd));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(lcd));
    ESP_ERROR_CHECK(esp_lcd_panel_init(lcd));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(lcd, true));
    /* On its side: 240 x 135 out of the middle of a 320 x 240 memory. */
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(lcd, true));
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(lcd, true, false));
    ESP_ERROR_CHECK(esp_lcd_panel_set_gap(lcd, 40, 53));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(lcd, true));
    for (unsigned i = 0; i < BUFFERS; ++i) {
        buffer[i] = heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!buffer[i]) ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    }
    for (unsigned g = 0; g < 256u; ++g) {
        const unsigned c = (g >> 3) << 11 | (g >> 2) << 5 | g >> 3;
        colour[g] = (uint16_t)(c >> 8 | c << 8);
    }
}

void adv_lcd_light(bool on) { (void)gpio_set_level(PIN_LIGHT, on ? 1u : 0u); }

static void flush(void *ctx, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                  const uint8_t *grey, size_t stride, bool last, cart_refresh_hint_t hint)
{
    (void)ctx;
    (void)last;
    (void)hint;
#if ADV_MIRROR
    for (unsigned j = 0; j < h; ++j) {
        for (unsigned i = 0; i < w; ++i) {
            uint8_t *b = &mirror[y + j][(x + i) / 8u];
            const unsigned bit = 0x80u >> ((x + i) % 8u);
            *b = (uint8_t)(grey[j * stride + i] < 128u ? *b | bit : *b & ~bit);
        }
    }
#endif
    for (unsigned from = 0; from < h; from += ROWS) {
        const unsigned rows = h - from < ROWS ? h - from : ROWS;
        (void)xSemaphoreTake(room, portMAX_DELAY);
        uint16_t *out = buffer[turn];
        turn = (turn + 1u) % BUFFERS;
        for (unsigned j = 0; j < rows; ++j) {
            const uint8_t *in = grey + (from + j) * stride;
            for (unsigned i = 0; i < w; ++i) out[j * w + i] = colour[in[i]];
        }
        const int top = (int)(y + from);
        ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(lcd, x, top, x + w, top + (int)rows, out + 0));
    }
}

cart_panel_t adv_lcd_panel(uint32_t caps)
{
    return (cart_panel_t){.width = ADV_WIDTH, .height = ADV_HEIGHT, .dpi = ADV_DPI, .caps = caps, .flush = flush};
}

void adv_lcd_print(void)
{
#if ADV_MIRROR
    for (unsigned j = 0; j < ADV_HEIGHT; ++j) {
        (void)fputs("SCREEN ", stdout);
        for (unsigned i = 0; i < ADV_WIDTH / 8u; ++i) (void)printf("%02x", mirror[j][i]);
        (void)fputc('\n', stdout);
    }
#endif
}
