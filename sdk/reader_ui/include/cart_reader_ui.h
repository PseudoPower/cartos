#ifndef CARTOS_SDK_READER_UI_H
#define CARTOS_SDK_READER_UI_H

#include "cart_reader_v1.h"
#include "cart_ui.h"

/* One document on one Canvas: opens it, shows a page, turns pages on swipes and
 * lets go of the page it replaced. While the reader looks at a page the next one
 * is prepared. cart_reader_menu.h adds settings and the table of contents.
 *
 * When the host changes the room for the canvas, the page is laid out again and
 * starts with the same text.
 *
 * A book of another service may lack the chapter asked for. Then missing is set and
 * the view waits, with the page before if there was one: once the chapter asked.chapter
 * has come, cart_reader_ui_go_to() with asked. Any other place will do too.
 *
 * Lives in the app's state. Pass every event to cart_reader_ui_event first.
 * At most one page is asked for at a time; swipes made meanwhile are carried out in
 * turn, and a later go_to or style replaces an earlier one still waiting. */
typedef enum {
    CART_READER_UI_CLOSED = 0,
    CART_READER_UI_OPENING = 1, /* until the first page is up */
    CART_READER_UI_READY = 2,
    CART_READER_UI_FAILED = 3,  /* nothing to show, see err */
    CART_READER_UI_CONVERTING = 4 /* the first time a book is opened: until all of it is
                                     converted, or cart_reader_ui_begin(). See state */
} cart_reader_ui_status_t;

typedef struct {
    uint32_t                canvas;
    uint16_t                ui_svc_id;
    uint16_t                svc_id;
    uint16_t                width;
    uint16_t                height;
    uint8_t                 format;
    int8_t                  turns;    /* swipes waiting, forward positive */
    bool                    has_goal;
    bool                    resume;   /* goal: where the book was left */
    bool                    styled;   /* style is set, else the service decides */
    bool                    preparing;  /* the page asked for is in a chapter not converted yet */
    bool                    missing;    /* asked is in a chapter that is not there. See below */
    bool                    look_ahead; /* the page shown has not been followed up yet */
    cart_reader_ui_status_t status;
    cart_err_t              err;      /* last failure; a READY page stays up */
    uint32_t                request;  /* in flight, 0 = none */
    uint32_t                ahead;    /* preparation in flight, 0 = none */
    uint32_t                chapters; /* these two since OPEN was answered */
    uint32_t                toc_entries;
    cart_reader_style_t     style;
    cart_reader_loc_t       goal;     /* where to go next */
    cart_reader_loc_t       asked;    /* what the render in flight will show */
    cart_handle_t           doc;
    cart_handle_t           page;     /* surface on the canvas */
    cart_reader_page_t      at;       /* valid while page is */
    cart_reader_state_t     state;    /* of the conversion, and of the chapter to go to */
} cart_reader_ui_t;

/* Starts opening. r must be zeroed state or a closed or failed view, and the
 * canvas already committed. Sends its own 28-byte surface batch without touching
 * ui's pending buffer. Status is OPENING on CART_OK, or FAILED with no held
 * document on failure. start may be NULL for where the
 * book was left. CART_ERR_BUSY while
 * a document is open, or after a close until the request it left behind is
 * answered. The request needs
 * up to 520 bytes of free room in ui's buffer. */
cart_err_t cart_reader_ui_open(cart_reader_ui_t *r, const cart_ui_t *ui, uint32_t canvas,
                               uint16_t reader_svc_id, const cart_reader_source_t *source,
                               const cart_reader_loc_t *start);

/* True if the event was for this view alone (NULL resumes return false). Check status
 * and err afterwards. */
bool cart_reader_ui_event(cart_reader_ui_t *r, const cart_event_t *ev);

/* Shows the first page without waiting for the rest. The chapter should be ready. */
cart_err_t cart_reader_ui_begin(cart_reader_ui_t *r);
/* As a swipe does, dir -1 or 1. */
void       cart_reader_ui_turn(cart_reader_ui_t *r, int dir);
/* The page shown, once more, for what else is drawn on it: cart_reader_ui_go_to()
 * with at.start. */
cart_err_t cart_reader_ui_go_to(cart_reader_ui_t *r, cart_reader_loc_t where);
/* Applies the style and lays the current page out again. While the document is
 * still opening, its first page comes in this style. */
cart_err_t cart_reader_ui_style(cart_reader_ui_t *r, const cart_reader_style_t *style);
/* Re-queries Canvas size and renders again if the laid-out box changed. */
cart_err_t cart_reader_ui_relayout(cart_reader_ui_t *r);

/* Clears the canvas and drops page and document. Leaving the app does this too.
 * Keep passing events: a late answer carries a handle that must be dropped. */
void cart_reader_ui_close(cart_reader_ui_t *r);

#endif /* CARTOS_SDK_READER_UI_H */
