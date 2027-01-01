#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

/* For TinyUSB: one drive at full speed, which is all this chip has. */
#include "esp_attr.h"

#define CFG_TUSB_OS             OPT_OS_FREERTOS
#define CFG_TUSB_OS_INC_PATH    freertos/
#define CFG_TUSB_DEBUG          0
#define CFG_TUD_ENABLED         1
#define CFG_TUD_MAX_SPEED       OPT_MODE_FULL_SPEED
#define CFG_TUD_DWC2_DMA_ENABLE 1
#define CFG_TUSB_MEM_SECTION    DRAM_DMA_ALIGNED_ATTR
#define CFG_TUSB_MEM_ALIGN      __attribute__((aligned(4)))
#define CFG_TUD_ENDPOINT0_SIZE  64
#define CFG_TUD_MSC             1
#define CFG_TUD_MSC_EP_BUFSIZE  8192 /* goes to the card in one piece */

#endif /* TUSB_CONFIG_H */
