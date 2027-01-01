/* The battery behind a divider on an input of the converter, which is all this
 * board tells about it, and light sleep until a key. */
#include "board.h"

#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_sleep.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#include "hal/usb_serial_jtag_ll.h"
#pragma GCC diagnostic pop

#define CHANNEL     ADC_CHANNEL_9 /* G10 */
#define DIVIDER     2
#define SAMPLES     16
#define SMOOTH      8    /* of so many readings */
#define NO_CELL     2500 /* mV. Less is no battery but an open input. */
#define REPLUG_MS   50   /* what a computer takes for an unplugged cable */

static adc_oneshot_unit_handle_t unit;
static adc_cali_handle_t         cali;
static int                       smooth; /* mV times SMOOTH, 0 = starts anew */

void adv_battery_init(void)
{
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&(adc_oneshot_unit_init_cfg_t){.unit_id = ADC_UNIT_1}, &unit));
    ESP_ERROR_CHECK(adc_oneshot_config_channel(unit, CHANNEL, &(adc_oneshot_chan_cfg_t){
        .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12}));
    const adc_cali_curve_fitting_config_t cfg = {
        .unit_id = ADC_UNIT_1, .chan = CHANNEL, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12
    };
    if (adc_cali_create_scheme_curve_fitting(&cfg, &cali) != ESP_OK) ESP_LOGE("battery", "not calibrated");
}

unsigned adv_battery_mv(void)
{
    int sum = 0;
    if (!cali) return 0u;
    for (int i = 0; i < SAMPLES; ++i) {
        int raw, mv;
        if (adc_oneshot_read(unit, CHANNEL, &raw) != ESP_OK || adc_cali_raw_to_voltage(cali, raw, &mv) != ESP_OK) return 0u;
        sum += mv;
    }
    const int mv = sum * DIVIDER / SAMPLES;
    if (mv < NO_CELL) {
        smooth = 0;
        return 0u;
    }
    smooth = smooth == 0 ? mv * SMOOTH : smooth + mv - smooth / SMOOTH;
    return (unsigned)(smooth / SMOOTH);
}

bool adv_usb_connected(void) { return usb_serial_jtag_is_connected(); }

void adv_sleep(unsigned seconds)
{
    /* Asleep, pins are cut off unless told otherwise. These hold the light off,
     * the chips unselected and the lines to them at rest. */
    static const uint8_t held[] = {8, 9, 12, 14, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43};
    for (size_t i = 0; i < sizeof(held); ++i) ESP_ERROR_CHECK(gpio_sleep_sel_dis((gpio_num_t)held[i]));
    adv_audio_sleep(true);
    adv_lcd_sleep(true);
    adv_keyboard_sleep(true);
    ESP_ERROR_CHECK(esp_sleep_enable_gpio_wakeup());
    if (seconds != 0u) ESP_ERROR_CHECK(esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000u));
    /* The controller stops. A computer would wait for it, and not look again. */
    usb_serial_jtag_ll_phy_enable_pull_override(&(usb_serial_jtag_pull_override_vals_t){0});
    usb_serial_jtag_ll_phy_enable_pad(false);
    (void)esp_light_sleep_start(); /* not at all with a key down */
    (void)esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    vTaskDelay(pdMS_TO_TICKS(REPLUG_MS));
    usb_serial_jtag_ll_phy_enable_pad(true);
    /* Back to what it is after a reset, where the override is off but D+ is set. */
    usb_serial_jtag_ll_phy_enable_pull_override(&(usb_serial_jtag_pull_override_vals_t){.dp_pu = true});
    usb_serial_jtag_ll_phy_disable_pull_override();
    adv_keyboard_sleep(false);
    adv_lcd_sleep(false);
    adv_audio_sleep(false);
    smooth = 0;
}
