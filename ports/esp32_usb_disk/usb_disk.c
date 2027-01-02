#include "usb_disk.h"

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_private/usb_phy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "tusb.h"

#include <stdatomic.h>
#include <string.h>

#define STACK     4096u
#define PRIORITY  5u
#define CORE      1
#define EP_OUT    0x01
#define EP_IN     0x81
#define HIGH      TUD_OPT_HIGH_SPEED

static struct {
    sdmmc_card_t     *card;
    usb_phy_handle_t  phy;
    SemaphoreHandle_t using_card; /* stop() keeps it */
    atomic_bool       on, ejected, failed;
} u;

/* ---- What it says it is ---- */

static const tusb_desc_device_t device = {
    .bLength = sizeof(tusb_desc_device_t), .bDescriptorType = TUSB_DESC_DEVICE, .bcdUSB = 0x0200,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE, .idVendor = 0x303A /* Espressif */, .idProduct = 0x4002,
    .bcdDevice = 0x0100, .iManufacturer = 1, .iProduct = 2, .iSerialNumber = 3, .bNumConfigurations = 1
};
#define CONFIGURATION(packet) { \
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, TUD_CONFIG_DESC_LEN + TUD_MSC_DESC_LEN, 0, 500), \
    TUD_MSC_DESCRIPTOR(0, 0, EP_OUT, EP_IN, packet) \
}
static const uint8_t at_full[] = CONFIGURATION(64);

#if HIGH
static const uint8_t at_high[] = CONFIGURATION(512);

/* What it would be at the other speed. */
static const tusb_desc_device_qualifier_t qualifier = {
    .bLength = sizeof(tusb_desc_device_qualifier_t), .bDescriptorType = TUSB_DESC_DEVICE_QUALIFIER, .bcdUSB = 0x0200,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE, .bNumConfigurations = 1
};

const uint8_t *tud_descriptor_device_qualifier_cb(void) { return (const uint8_t *)&qualifier; }

const uint8_t *tud_descriptor_other_speed_configuration_cb(uint8_t index)
{
    static uint8_t other[sizeof(at_full)];
    (void)index;
    memcpy(other, tud_speed_get() == TUSB_SPEED_HIGH ? at_full : at_high, sizeof(other));
    other[1] = TUSB_DESC_OTHER_SPEED_CONFIG;
    return other;
}
#endif

const uint8_t *tud_descriptor_device_cb(void) { return (const uint8_t *)&device; }

const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
#if HIGH
    if (tud_speed_get() == TUSB_SPEED_HIGH) return at_high;
#endif
    return at_full;
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t language)
{
    static uint16_t out[32]; /* head, then UTF-16 */
    (void)language;
    char text[32] = "";
    size_t n = 0u;
    if (index == 0u) {
        out[1] = 0x0409; /* English */
        n = 1u;
    } else if (index == 1u) {
        (void)strcpy(text, "CartOS");
    } else if (index == 2u) {
        (void)strcpy(text, "CartOS SD card");
    } else if (index == 3u) {
        uint8_t mac[6] = {0};
        (void)esp_efuse_mac_get_default(mac);
        (void)snprintf(text, sizeof(text), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    } else {
        return NULL;
    }
    for (; index != 0u && text[n] != '\0'; ++n) out[1u + n] = (uint8_t)text[n];
    out[0] = (uint16_t)(TUSB_DESC_STRING << 8 | (2u * n + 2u));
    return out;
}

void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor[8], uint8_t product[16], uint8_t revision[4])
{
    (void)lun;
    memcpy(vendor, "CartOS  ", 8);
    memcpy(product, "SD card         ", 16);
    memcpy(revision, "1.0 ", 4);
}

/* ---- The drive. All on the USB task. ---- */

bool tud_msc_test_unit_ready_cb(uint8_t lun)
{
    if (!atomic_load(&u.ejected)) return true;
    (void)tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0x00); /* no medium */
    return false;
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t *count, uint16_t *size)
{
    (void)lun;
    const bool there = !atomic_load(&u.ejected);
    *count = there ? (uint32_t)u.card->csd.capacity : 0u;
    *size = (uint16_t)u.card->csd.sector_size;
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power, bool start, bool load_eject)
{
    (void)lun;
    (void)power;
    if (load_eject) atomic_store(&u.ejected, !start);
    return true;
}

static int32_t transfer(uint32_t sector, uint32_t offset, void *buf, uint32_t size, bool write)
{
    const uint32_t each = (uint32_t)u.card->csd.sector_size, count = size / each;
    if (offset != 0u || count == 0u || size % each != 0u || sector >= (uint32_t)u.card->csd.capacity ||
        count > (uint32_t)u.card->csd.capacity - sector) {
        return TUD_MSC_RET_ERROR;
    }
    (void)xSemaphoreTake(u.using_card, portMAX_DELAY);
    const esp_err_t err = write ? sdmmc_write_sectors(u.card, buf, sector, count)
                                : sdmmc_read_sectors(u.card, buf, sector, count);
    (void)xSemaphoreGive(u.using_card);
    if (err == ESP_OK) return (int32_t)size;
    atomic_store(&u.failed, true);
    return TUD_MSC_RET_ERROR;
}

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t sector, uint32_t offset, void *buf, uint32_t size)
{
    (void)lun;
    return transfer(sector, offset, buf, size, false);
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t sector, uint32_t offset, uint8_t *buf, uint32_t size)
{
    (void)lun;
    return transfer(sector, offset, buf, size, true);
}

/* Each write has reached the card when it is answered, so there is nothing to
 * do for SYNCHRONIZE CACHE (10). */
int32_t tud_msc_scsi_cb(uint8_t lun, const uint8_t cmd[16], void *buf, uint16_t size)
{
    (void)buf;
    (void)size;
    if (cmd[0] == 0x35u) return 0;
    (void)tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0x00);
    return -1;
}

void tud_mount_cb(void) { atomic_store(&u.ejected, false); } /* plugged in again */

/* ---- On and off ---- */

static void usb_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(USB_DISK_QUIET_MS));
    const tusb_rhport_init_t init = {.role = TUSB_ROLE_DEVICE, .speed = HIGH ? TUSB_SPEED_HIGH : TUSB_SPEED_FULL};
    if (!tusb_rhport_init(0, &init)) {
        atomic_store(&u.failed, true);
        vTaskDelete(NULL);
    }
    for (;;) tud_task();
}

static bool connect_to(usb_phy_controller_t what)
{
    return usb_new_phy(&(usb_phy_config_t){
        .controller = what, .target = HIGH ? USB_PHY_TARGET_UTMI : USB_PHY_TARGET_INT,
        .otg_mode = USB_OTG_MODE_DEVICE, .otg_speed = HIGH ? USB_PHY_SPEED_HIGH : USB_PHY_SPEED_FULL
    }, &u.phy) == ESP_OK;
}

static void disconnect(void)
{
    (void)usb_del_phy(u.phy);
    if (!HIGH) (void)connect_to(USB_PHY_CTRL_SERIAL_JTAG); /* this choice survives a restart */
}

bool usb_disk_start(sdmmc_card_t *card)
{
    if (atomic_load(&u.on) || !card || card->csd.sector_size != 512 || sdmmc_get_status(card) != ESP_OK) return false;
    u.card = card;
    if (!u.using_card) u.using_card = xSemaphoreCreateMutex();
    if (!u.using_card || !connect_to(USB_PHY_CTRL_OTG)) return false;
    if (xTaskCreatePinnedToCore(usb_task, "usb", STACK, NULL, PRIORITY, NULL, CORE) != pdPASS) {
        disconnect();
        return false;
    }
    atomic_store(&u.on, true);
    return true;
}

usb_disk_state_t usb_disk_state(void)
{
    if (!atomic_load(&u.on)) return USB_DISK_OFF;
    if (atomic_load(&u.failed)) return USB_DISK_FAILED;
    /* The chip cannot see the cable go: the bus falls silent, as with a computer asleep. */
    if (!tud_mounted() || tud_suspended()) return atomic_load(&u.ejected) ? USB_DISK_EJECTED : USB_DISK_WAITING;
    return atomic_load(&u.ejected) ? USB_DISK_EJECTED : USB_DISK_IN_USE;
}

void usb_disk_stop(void)
{
    if (!atomic_load(&u.on)) return;
    (void)xSemaphoreTake(u.using_card, portMAX_DELAY);
    (void)tud_disconnect();
    vTaskDelay(pdMS_TO_TICKS(USB_DISK_QUIET_MS));
    disconnect();
}
