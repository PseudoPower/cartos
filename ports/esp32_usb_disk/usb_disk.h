#ifndef USB_DISK_H
#define USB_DISK_H

/* A memory card as a USB drive, on the ESP32-S3 at full speed and on the ESP32-S31
 * at high speed. Nobody else may use the card meanwhile.
 *
 * On the S3 it takes the USB connector away from the serial port, which comes back
 * with stop(). On the S31 both have pins of their own: where a board has them share
 * one connector, switch it within USB_DISK_QUIET_MS after start(), and back after
 * stop(). */
#include "sdmmc_cmd.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define USB_DISK_QUIET_MS 300u /* long enough for the computer to notice */

typedef enum {
    USB_DISK_OFF, USB_DISK_WAITING, USB_DISK_IN_USE, USB_DISK_EJECTED,
    USB_DISK_FAILED /* the card refused to read or write, since start() */
} usb_disk_state_t;

bool             usb_disk_start(sdmmc_card_t *card);
usb_disk_state_t usb_disk_state(void);
/* Lets a write in progress finish. The chip has to restart before the next start(). */
void             usb_disk_stop(void);

#ifdef __cplusplus
}
#endif

#endif /* USB_DISK_H */
