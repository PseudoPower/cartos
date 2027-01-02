#ifndef CARTOS_PAPER_KEYS_H
#define CARTOS_PAPER_KEYS_H

/* The keys a reader with electronic paper can have, and what they do at first. The
 * numbers are those of bsp_key_t in eink_bsp; the ports that include both compare them. */
#include "mod_keys.h"

enum {
    PAPER_KEY_POWER = 0, PAPER_KEY_BOOT = 1, PAPER_KEY_VOLUME_UP = 2, PAPER_KEY_VOLUME_DOWN = 3,
    PAPER_KEY_PAGE_PREV = 4, PAPER_KEY_PAGE_NEXT = 5, PAPER_KEY_BACK = 6, PAPER_KEY_CONFIRM = 7,
    PAPER_KEY_HOME = 8, PAPER_KEY_COVER_HOME = 9, PAPER_KEY_COVER_PREV = 10, PAPER_KEY_COVER_NEXT = 11
};
/* A Wuming 4.7: three below the screen, four at the right side. */
#define PAPER_KEYS_470 0xe0fu

extern const mod_keys_device_t paper_keys;
/* For mod_keys_cfg_t, from a bit for each number this model has. */
uint32_t paper_keys_missing(uint32_t has);

#endif /* CARTOS_PAPER_KEYS_H */
