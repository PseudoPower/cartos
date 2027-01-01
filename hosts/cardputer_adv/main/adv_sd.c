#include "board.h"

#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

#include <sys/stat.h>

#define PIN_CS   12
#define PIN_MOSI 14
#define PIN_SCLK 40
#define PIN_MISO 39

static sdmmc_card_t *card;

sdmmc_card_t *adv_sd_card(void) { return card; }

adv_sd_t adv_sd_mount(const char **out_music)
{
    static bool bus_ready;
    if (!bus_ready) {
        const spi_bus_config_t bus = {
            .mosi_io_num = PIN_MOSI, .miso_io_num = PIN_MISO, .sclk_io_num = PIN_SCLK,
            .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 4096
        };
        ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
        bus_ready = true;
    }
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = SPI2_HOST;
    slot.gpio_cs = PIN_CS;
    /* Never formats: the card is the user's. */
    const esp_vfs_fat_mount_config_t mount = {.format_if_mount_failed = false, .max_files = 4};
    const esp_err_t err = esp_vfs_fat_sdspi_mount("/sd", &host, &slot, &mount, &card);
    if (err != ESP_OK) {
        card = NULL;
        static esp_err_t last;
        if (err != last) ESP_LOGE("sd", "%s", esp_err_to_name(err));
        last = err;
        /* ESP_FAIL comes from the file system, after the card itself has answered. */
        return err == ESP_FAIL ? ADV_SD_NOT_FAT : ADV_SD_NO_CARD;
    }
    static const char *const places[] = {"/sd/music", "/sd/mp3"}; /* in any case, on FAT */
    *out_music = "/sd";
    for (size_t i = sizeof(places) / sizeof(places[0]); i-- != 0u;) {
        struct stat st;
        if (stat(places[i], &st) == 0 && S_ISDIR(st.st_mode)) *out_music = places[i];
    }
    ESP_LOGI("sd", "%u MiB, music in %s",
             (unsigned)((uint64_t)card->csd.capacity * (uint64_t)card->csd.sector_size >> 20), *out_music);
    return ADV_SD_READY;
}
