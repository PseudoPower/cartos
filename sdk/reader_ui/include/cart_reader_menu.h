#ifndef CARTOS_SDK_READER_MENU_H
#define CARTOS_SDK_READER_MENU_H

#include "cart_reader_ui.h"

/* Settings, full screen where the host has a status bar, and table of contents over a cart_reader_ui_t, one sheet at a time.
 * More settings, and what a tap on each ninth of the page does, have sheets of their
 * own. Where keys can be changed there is a way to the settings of those, which ends
 * the app. An app with rows for the former takes the click on more itself: then
 * cart_reader_menu_more(), its rows, and a commit. A tap beside a sheet closes it.
 * Lives in the app's state, zeroed at first. Give every event to
 * cart_reader_menu_event() before cart_reader_ui_event(). Needs 1.5 KiB in the
 * buffer of ui. Every function commits what it adds, along with anything the
 * app has staged. */
#define CART_READER_MENU_ROWS 10u /* contents shown at a time, at most */

typedef struct {
    uint32_t          sheet;    /* 0 = hidden. The app may add rows of its own */
    uint32_t          actions;  /* a row of buttons in it, last, for the app too */
    uint32_t          contents; /* button that opens the table of contents */
    uint32_t          rows;     /* column among them for rows of the app */
    uint32_t          more;     /* button that opens more settings */
    bool              in_more;  /* those are shown */
    uint32_t          size, line, margin, words, before, after; /* the last two: chapters */
    uint32_t          gap, indent, justify, pictures, full, areas, keys;
    uint32_t          area[CART_READER_TAPS]; /* buttons: the ninths, or what to choose from */
    uint32_t          usual;    /* button: as it was at first */
    uint8_t           chosen;   /* ninth + 1 to choose for, 0 = none yet */
    uint8_t           taps[CART_READER_TAPS];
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
cart_err_t cart_reader_menu_more(cart_reader_menu_t *m, cart_ui_t *ui, const cart_reader_ui_t *r,
                                 uint32_t screen);
cart_err_t cart_reader_menu_contents(cart_reader_menu_t *m, cart_ui_t *ui, const cart_reader_ui_t *r,
                                     uint32_t screen);
void       cart_reader_menu_hide(cart_reader_menu_t *m, cart_ui_t *ui);

/* True if the event was for the menu. Also takes CART_KEY_BACK while shown. */
bool cart_reader_menu_event(cart_reader_menu_t *m, cart_ui_t *ui, cart_reader_ui_t *r, uint32_t screen,
                            const cart_event_t *ev);

/* How pages look now, to m->style. */
void cart_reader_menu_style(cart_reader_menu_t *m, const cart_reader_ui_t *r);
/* What a tap at x, y of the page is for: cart_reader_tap_t. */
uint32_t cart_reader_menu_tap(const cart_reader_ui_t *r, int32_t x, int32_t y);

#endif /* CARTOS_SDK_READER_MENU_H */
