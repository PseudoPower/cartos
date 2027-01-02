#ifndef CARTOS_SDK_READER_MENU_H
#define CARTOS_SDK_READER_MENU_H

#include "cart_reader_ui.h"

/* Settings, full screen where the host has a status bar, and table of contents over a cart_reader_ui_t, one sheet at a time.
 * Lives in the app's state, zeroed at first. Give every event to
 * cart_reader_menu_event() before cart_reader_ui_event(). Needs 1.5 KiB in the
 * buffer of ui. Every function commits what it adds, along with anything the
 * app has staged. */
#define CART_READER_MENU_ROWS 10u /* contents shown at a time, at most */

typedef struct {
    uint32_t          sheet;    /* 0 = hidden. The app may add rows of its own */
    uint32_t          actions;  /* a row of buttons in it, last, for the app too */
    uint32_t          contents; /* button that opens the table of contents */
    uint32_t          size, line, margin, words, justify, full;
    uint32_t          list;     /* 0 unless the contents are shown */
    uint32_t          row[CART_READER_MENU_ROWS];
    cart_reader_loc_t at[CART_READER_MENU_ROWS]; /* chapter UINT32_MAX: not loaded */
    uint32_t          want;     /* first entry to show */
    uint32_t          want_count;
    uint32_t          request;  /* in flight, 0 = none */
    uint32_t          asked;    /* its first entry */
    cart_reader_style_t style;  /* as the service has it, for all books */
    cart_err_t        err;      /* last failure */
} cart_reader_menu_t;

/* The settings, when the page is tapped in the middle or for CART_KEY_MENU. */
cart_err_t cart_reader_menu_show(cart_reader_menu_t *m, cart_ui_t *ui, const cart_reader_ui_t *r,
                                 uint32_t screen);
cart_err_t cart_reader_menu_contents(cart_reader_menu_t *m, cart_ui_t *ui, const cart_reader_ui_t *r,
                                     uint32_t screen);
void       cart_reader_menu_hide(cart_reader_menu_t *m, cart_ui_t *ui);

/* True if the event was for the menu. Also takes CART_KEY_BACK while shown. */
bool cart_reader_menu_event(cart_reader_menu_t *m, cart_ui_t *ui, cart_reader_ui_t *r, uint32_t screen,
                            const cart_event_t *ev);

#endif /* CARTOS_SDK_READER_MENU_H */
