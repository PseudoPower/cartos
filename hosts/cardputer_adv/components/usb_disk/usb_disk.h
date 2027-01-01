#ifndef USB_DISK_H
#define USB_DISK_H

/* A memory card as a USB drive. It takes the USB connector away from the serial
 * port, which comes back with stop(). Nobody else may use the card meanwhile. */
#include "sdmmc_cmd.h"

#include <stdbool.h>

typedef enum {
    USB_DISK_OFF, USB_DISK_WAITING, USB_DISK_IN_USE, USB_DISK_EJECTED,
    USB_DISK_FAILED /* the card refused to read or write, since start() */
} usb_disk_state_t;

bool             usb_disk_start(sdmmc_card_t *card);
usb_disk_state_t usb_disk_state(void);
/* Lets a write in progress finish. The chip has to restart before the next start(). */
void             usb_disk_stop(void);

#endif /* USB_DISK_H */
