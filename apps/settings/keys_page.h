#ifndef SETTINGS_KEYS_PAGE_H
#define SETTINGS_KEYS_PAGE_H

/* The pages for the keys: which there are, one of them, and what it can do. Each is a
 * Screen that takes the place of the one before. */
#include "cart_keys_v1.h"
#include "cart_ui.h"

#define KEYS_ROWS   7u
#define KEYS_SCENES 5u /* "" among them. More would not fit beside each other */

typedef struct {
    uint16_t        svc;  /* 0 = nothing to change on this device */
    uint8_t         page; /* 0 = none is open */
    uint8_t         scenes, scene, press;
    char            id[KEYS_SCENES][CART_SCENE_ID_MAX];
    uint32_t        count, first; /* of the list that is shown */
    uint32_t        nth;          /* of the keys */
    cart_keys_key_t key;
    uint8_t         action[KEYS_ROWS]; /* as the rows show them */
    uint32_t        screen, pills, line, list, row[KEYS_ROWS], how[2], usual; /* nodes */
    uint32_t        sheet, sure, close;
    char            text[160];
} keys_page_t;

/* In place of the Screen old, 0 = none. scene is where to begin, "" = everywhere. */
cart_err_t keys_page_open(keys_page_t *p, cart_ui_t *ui, uint32_t old, const char *scene);
/* out_done: back to the settings, in place of p->screen. */
cart_err_t keys_page_event(keys_page_t *p, cart_ui_t *ui, const cart_event_t *ev, bool *out_done);

#endif /* SETTINGS_KEYS_PAGE_H */
