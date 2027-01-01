#ifndef CARTOS_UI_LVGL_H
#define CARTOS_UI_LVGL_H

/* ui.tree v1 on LVGL 9.5, grey, without animation or inertia, for paper-like
 * panels. LVGL is one global, so there is one instance. Main thread only.
 *
 * A batch is first tried on a copy of the tree that holds structure, handles and
 * memory estimate. Only when all of it is acceptable does it touch a widget.
 * Each application is charged CART_UI_LVGL_APP_BYTES, once, with its first
 * batch. What it may build is limited by estimates that the tests hold against
 * what LVGL really takes. */
#include "cart_font.h"
#include "cart_panel.h"
#include "cart_ui_v1.h"

#include "lvgl.h"

#define CART_UI_LVGL_APP_BYTES (128u * 1024u)
#define CART_UI_LVGL_NODES     160u
#define CART_UI_LVGL_IDLE      UINT32_MAX

typedef struct cart_ui_lvgl cart_ui_lvgl_t;

typedef struct {
    cart_sys_hal_t sys;   /* memory and clock */
    cart_panel_t   panel;
    cart_font_t   *font;  /* shared, NULL for the built-in 16 px fallback alone */
} cart_ui_lvgl_cfg_t;

cart_err_t     cart_ui_lvgl_create(const cart_ui_lvgl_cfg_t *cfg, cart_ui_lvgl_t **out);
void           cart_ui_lvgl_destroy(cart_ui_lvgl_t *ui); /* after cart_host_shutdown */
cart_service_t cart_ui_lvgl_service(cart_ui_lvgl_t *ui);

/* Draws what changed, repeats events the host had no room for and watches for a
 * long press. Returns milliseconds until it wants to run again without input.
 * Between two applications the last picture stays. */
uint32_t cart_ui_lvgl_tick(cart_ui_lvgl_t *ui);

/* One finger or the mouse. Call for every press, move and release. */
void cart_ui_lvgl_pointer(cart_ui_lvgl_t *ui, int32_t x, int32_t y, bool pressed);
/* Turns the list or canvas in front, dir -1 or 1. False if there is none: the
 * host then posts the key to the application. */
bool cart_ui_lvgl_turn(cart_ui_lvgl_t *ui, int dir);

/* The host's own screen over everything, for when no application can run.
 * NULL title removes it. */
void cart_ui_lvgl_notice(cart_ui_lvgl_t *ui, const char *title, const char *text);

/* ---- For replay and tests ---- */
/* Centre of the first visible text that contains needle, notice included. */
bool cart_ui_lvgl_find(cart_ui_lvgl_t *ui, const char *needle, int32_t *out_x, int32_t *out_y);

typedef struct {
    uint32_t nodes;
    size_t   app_bytes;    /* LVGL memory of the application's widgets now */
    size_t   app_estimate; /* never below app_bytes */
    size_t   base_bytes;   /* everything else LVGL holds */
} cart_ui_lvgl_stats_t;
void cart_ui_lvgl_stats(const cart_ui_lvgl_t *ui, cart_ui_lvgl_stats_t *out);

#endif /* CARTOS_UI_LVGL_H */
