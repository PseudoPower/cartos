#ifndef CARTOS_SDK_UI_H
#define CARTOS_SDK_UI_H

#include "cart_guest.h"
#include "cart_ui_v1.h"

/* Builds ui.tree batches and hands out node IDs. Lives in the app's state; the
 * buffer is the app's too and limits one batch.
 *
 *   cart_ui_init(&s->ui, svc, s->buf, sizeof(s->buf));
 *   s->screen = cart_ui_add(&s->ui, CART_UI_SCREEN, 0);
 *   s->title  = cart_ui_add(&s->ui, CART_UI_TEXT, s->screen);
 *   cart_ui_text(&s->ui, s->title, CART_UI_PROP_TEXT, "Hello");
 *   err = cart_ui_commit(&s->ui, CART_REFRESH_AUTO);
 *
 * Nothing is visible before commit. A batch that did not fit reports
 * CART_ERR_OVERFLOW there, and no part of it is sent. After commit, good or
 * bad, the builder is empty again. IDs are never reused, so an ID from a failed
 * batch simply names nothing. */
typedef struct {
    cart_wr_t w;
    uint32_t  last_id;
    uint16_t  svc_id;
} cart_ui_t;

void       cart_ui_init(cart_ui_t *ui, uint16_t svc_id, uint8_t *buf, size_t cap);
uint32_t   cart_ui_add(cart_ui_t *ui, cart_ui_kind_t kind, uint32_t parent);
void       cart_ui_text(cart_ui_t *ui, uint32_t node, cart_ui_prop_t prop, const char *text);
void       cart_ui_set(cart_ui_t *ui, uint32_t node, cart_ui_prop_t prop, uint32_t value);
void       cart_ui_move(cart_ui_t *ui, uint32_t node, uint32_t parent, uint32_t index);
void       cart_ui_remove(cart_ui_t *ui, uint32_t node);
cart_err_t cart_ui_commit(cart_ui_t *ui, cart_refresh_hint_t hint);

cart_err_t cart_ui_metrics(const cart_ui_t *ui, cart_ui_metrics_t *out);
cart_err_t cart_ui_size(const cart_ui_t *ui, uint32_t node,
                        uint16_t *out_width, uint16_t *out_height);

/* What stands in a CART_UI_TEXT_INPUT, terminated. CART_ERR_OVERFLOW if cap is not
 * more than its length; CART_UI_TEXT_MAX + 1 always is. */
cart_err_t cart_ui_get_text(const cart_ui_t *ui, uint32_t node, char *out, size_t cap);

/* Whether the screen is full now. choose: the person's wish, kept by the host for
 * this application; NULL only asks. CART_ERR_INVALID without CART_UI_CAP_STATUS_BAR. */
cart_err_t cart_ui_full_screen(const cart_ui_t *ui, const bool *choose, bool *out_on);

/* Leave CART_UI_SURFACE_HEAD_SIZE bytes before the first row in buf.
 * Drop the returned handle after committing it to the tree. */
cart_err_t cart_ui_surface(const cart_ui_t *ui, uint8_t *buf, size_t cap, uint16_t width,
                           uint16_t height, uint16_t stride, cart_pixel_fmt_t fmt,
                           cart_refresh_hint_t hint, cart_handle_t *out);

#endif /* CARTOS_SDK_UI_H */
