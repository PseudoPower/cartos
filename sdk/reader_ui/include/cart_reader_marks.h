#ifndef CARTOS_SDK_READER_MARKS_H
#define CARTOS_SDK_READER_MARKS_H

#include "cart_reader_menu.h"

/* Marking text over a cart_reader_ui_t. A long press selects a word, and the finger
 * goes on from there; then a panel offers four styles and a note. A tap on what is
 * marked brings up what can be changed. Two entries in the menu: all marks of the
 * book in a list, and a bookmark for the page. A word that the service can look up
 * has a card: by a tap if its meaning is above it, or else from the panel. What is
 * on the card when it closes is marked as unknown from then on.
 *
 * Lives in the app's state, zeroed at first. Needs 2.5 KiB in the buffer of ui. Give
 * every event to cart_reader_marks_event() before the menu and the view. */
#define CART_READER_MARKS_ROWS 8u

typedef enum {
    CART_READER_MARKS_NONE = 0,  /* not for the marks */
    CART_READER_MARKS_DONE = 1,
    CART_READER_MARKS_MIDDLE = 2, /* a tap in the middle of the page: time for the menu */
    CART_READER_MARKS_OTHERS = 3, /* a tap on what others marked: others, for the service of the book */
    CART_READER_MARKS_BACK = 4    /* a tap that stands for CART_KEY_BACK */
} cart_reader_marks_result_t;

typedef struct {
    uint32_t          canvas;
    bool              touch;    /* without it: list and bookmarks only */
    uint8_t           mode;
    uint8_t           what;     /* the request in flight is for */
    uint32_t          request;  /* 0 = none */
    uint32_t          sheet;    /* or panel, 0 = none */
    bool              above;    /* the panel is at the upper edge */
    /* The finger. */
    bool              moved, lifted, grab, extend, clear; /* the last three wait to be sent */
    int16_t           x, y, x0, y0;
    uint32_t          length;   /* of the selection */
    cart_reader_loc_t from;     /* where it starts, or the word */
    bool              word;     /* it can be looked up */
    uint16_t          top, bottom;
    /* The mark in the panel. 0 = a new one */
    uint32_t          mark;
    uint32_t          others;
    uint16_t          style;
    bool              marked;   /* the page had a bookmark when the menu came up */
    bool              bare;     /* a bookmark: nothing but to remove it */
    bool              too_long; /* the note, to be changed here */
    uint32_t          button[4], pills, write, remove, save, cancel, input;
    /* The word on the card. Looking it up marks it as unknown when the card closes. */
    uint32_t          look_up, know, unknown, choice[2];
    uint8_t           each;     /* entries in a row of choice */
    bool              spared;   /* the person has taken that back */
    uint16_t          state, was;
    uint16_t          svc_id;
    cart_reader_lookup_t entry;
    cart_reader_lookup_t learn; /* waits to be sent, length 0 = nothing */
    /* The list and the entries in the menu. */
    uint32_t          open_list, bookmark, list;
    uint32_t          row[CART_READER_MARKS_ROWS];
    cart_reader_loc_t at[CART_READER_MARKS_ROWS];
    uint32_t          id[CART_READER_MARKS_ROWS];
    uint16_t          flags[CART_READER_MARKS_ROWS];
    uint8_t           look[CART_READER_MARKS_ROWS];
    uint32_t          total, want, want_count, asked;
    cart_err_t        err;      /* last failure */
    char              text[CART_READER_NOTE_MAX + 1u];
} cart_reader_marks_t;

/* With the batch that makes the canvas, or a later one. */
void cart_reader_marks_attach(cart_reader_marks_t *m, cart_ui_t *ui, uint32_t canvas);
/* Before the document is closed. Commits if there was anything to take away. */
void cart_reader_marks_detach(cart_reader_marks_t *m, cart_ui_t *ui);
/* To the menu that was just shown; not committed. */
void cart_reader_marks_menu(cart_reader_marks_t *m, cart_ui_t *ui, const cart_reader_ui_t *r,
                            const cart_reader_menu_t *menu);
cart_reader_marks_result_t cart_reader_marks_event(cart_reader_marks_t *m, cart_ui_t *ui, cart_reader_ui_t *r,
                                                   cart_reader_menu_t *menu, uint32_t screen, const cart_event_t *ev);

#endif /* CARTOS_SDK_READER_MARKS_H */
