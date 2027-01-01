#ifndef ADV_BOARD_H
#define ADV_BOARD_H

/* M5Stack Cardputer ADV. Pins after M5GFX and M5Unified and the vendor's table. */
#include "cart_listen.h"
#include "cart_panel.h"
#include "cart_pcm.h"

#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sd_protocol_types.h"

#define ADV_WIDTH  240
#define ADV_HEIGHT 135
#define ADV_DPI    241

/* ---- Screen: ST7789V2 on SPI3. Main task only. ---- */
void         adv_lcd_init(void);
cart_panel_t adv_lcd_panel(uint32_t caps);
void         adv_lcd_light(unsigned percent); /* 0 = dark */
void         adv_lcd_sleep(bool on); /* keeps the picture */
void         adv_lcd_print(void); /* with ADV_MIRROR: the picture on stdout, RGB332 in hex */

/* ---- Keyboard: TCA8418 on the bus it shares with the sound chip. ---- */
typedef struct {
    char key;  /* what is printed on it, unshifted, or one of these */
    bool down;
} adv_key_t;
#define ADV_KEY_ENTER     '\n'
#define ADV_KEY_TAB       '\t'
#define ADV_KEY_BACKSPACE '\b'
#define ADV_KEY_OTHER     '\x01' /* Shift, Ctrl, Opt and Alt */
#define ADV_KEY_FN        '\x02'
#define ADV_KEY_G0        '\x03' /* the button on the edge, comes without a release */

i2c_master_bus_handle_t adv_i2c_init(void);
bool adv_keyboard_init(i2c_master_bus_handle_t bus, TaskHandle_t wake); /* notified of presses */
bool adv_keyboard_next(adv_key_t *out);
void adv_keyboard_sleep(bool on); /* on: a key wakes the chip. Off: forgets that key. */

/* ---- Sound: ES8311 on I2S. The speaker turns itself off for headphones. ---- */
bool           adv_audio_init(i2c_master_bus_handle_t bus);
cart_pcm_api_t adv_audio_pcm(void);
cart_listen_t  adv_audio_listen(void); /* to what adv_audio_pcm() plays */
void           adv_audio_sleep(bool on);
uint32_t       adv_audio_gaps(void); /* times the queue ran dry while something played */

/* ---- Supply. Main task only. ---- */
void     adv_battery_init(void);
unsigned adv_battery_mv(void);    /* 0 = no battery, as with the switch on the edge off */
bool     adv_usb_connected(void); /* to a computer: a charger cannot be told */
/* Everything stands still, memory stays. Returns after a key, or the time if it is
 * not 0. The screen has to be dark and the sound paused. */
void     adv_sleep(unsigned seconds);

/* ---- What survives without power. Main task only. ---- */
void adv_store_init(void);
bool adv_store_load(uint32_t id, uint32_t *out); /* false if it was never saved */
void adv_store_save(uint32_t id, uint32_t value);
bool adv_store_load_bytes(const char *name, void *out, size_t *len); /* in: room, out: what it takes */
void adv_store_save_bytes(const char *name, const void *data, size_t len);

/* ---- microSD on SPI2. NOT_FAT: the card answers, but cannot be mounted. ---- */
typedef enum { ADV_SD_READY, ADV_SD_NO_CARD, ADV_SD_NOT_FAT } adv_sd_t;
adv_sd_t adv_sd_mount(const char **out_music); /* where the music is */
sdmmc_card_t *adv_sd_card(void); /* NULL before READY. CartOS never writes to it. */

#endif /* ADV_BOARD_H */
