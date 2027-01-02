#ifndef CARTOS_UI_LVGL_H
#define CARTOS_UI_LVGL_H

/* ui.tree v1 on LVGL 9.5, grey, without animation or inertia, for paper-like
 * panels. LVGL is one global, so there is one instance. Main thread only.
 *
 * A batch is first tried on a copy of the tree that holds structure, handles and
 * memory estimate. Only when all of it is acceptable does it touch a widget.
 * Each application is charged CART_UI_LVGL_APP_BYTES, once, with its first
 * batch. What it may build is limited by estimates that the tests hold against
 * what LVGL really takes.
 *
 * With CART_UI_CAP_KEYS in the panel's capabilities one control has the focus,
 * shown in reverse, and keys move and press it.
 *
 * With CART_UI_CAP_TOUCH nothing that can be pressed is less than 9 mm high, by the
 * dpi of the panel, except on a compact screen. What is pressed is in reverse. */
#include "cart_font.h"
#include "cart_icon.h"
#include "cart_panel.h"
#include "cart_listen.h"
#include "cart_ui_v1.h"

#include "lvgl.h"

#define CART_UI_LVGL_APP_BYTES (128u * 1024u)
#define CART_UI_LVGL_NODES     160u
#define CART_UI_LVGL_IDLE      UINT32_MAX

typedef struct cart_ui_lvgl cart_ui_lvgl_t;

/* What the person chose for an application, see CART_UI_PROP_FULL_SCREEN. */
typedef struct {
    void *ctx;
    bool (*load)(void *ctx, const char *app_id, bool *out_on); /* false = nothing was kept. NULL: never */
    void (*save)(void *ctx, const char *app_id, bool on);      /* NULL: forgotten when the application ends */
} cart_ui_lvgl_full_t;

typedef struct {
    cart_sys_hal_t sys;   /* memory and clock */
    cart_panel_t   panel;
    cart_font_t   *font;  /* shared, NULL for the fallback alone */
    const lv_font_t *fallback; /* for what font lacks, NULL = LVGL's 16 px one */
    uint32_t       app_bytes;  /* charged per application, 0 = CART_UI_LVGL_APP_BYTES */
    cart_listen_t   listen;      /* for CART_UI_VISUAL, read = NULL: none. Adds CART_UI_CAP_VISUAL */
    cart_icons_t   icons;      /* of applications, for tiles; find = NULL: none */
    uint8_t        first_soft_key; /* printed on the key below the first button of a key bar, 0 = no such keys */
    bool           two_tone;   /* paper: no shades except in pictures and canvases of the application */
    bool           status_bar; /* a bar of its own above every application: time, what plays, network, battery. Else
                                  the battery alone, in a title at the upper edge */
    cart_ui_lvgl_full_t full;  /* with status_bar */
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
 * host then posts the key to the application. With CART_UI_CAP_KEYS lists are
 * left to cart_ui_lvgl_key(), so an application can use these keys itself. */
bool cart_ui_lvgl_turn(cart_ui_lvgl_t *ui, int dir);

/* CART_KEY_UP, DOWN, LEFT, RIGHT and SELECT go to the focus: a list moves by one
 * item up and down and by a page to the sides, tiles in all four directions.
 * False if they are not for it: no CART_UI_CAP_KEYS, a canvas in front or nothing
 * to press. */
bool cart_ui_lvgl_key(cart_ui_lvgl_t *ui, uint32_t key);

/* The key below the nth button of the key bar in front, from 0. Of a bar
 * below a card only those for the focus work. False if there is none. */
bool cart_ui_lvgl_soft_key(cart_ui_lvgl_t *ui, uint32_t nth);

/* The screen is dark: nothing is drawn until it is on again. */
void cart_ui_lvgl_sleep(cart_ui_lvgl_t *ui, bool on);

/* Something else was on the panel: the next tick draws all of it again. */
void cart_ui_lvgl_redraw(cart_ui_lvgl_t *ui, cart_refresh_hint_t hint);

/* Shows for a moment, along the upper edge, what a key of the host has set. */
void cart_ui_lvgl_level(cart_ui_lvgl_t *ui, const char *name, uint32_t percent);

/* In the status bar; without one these two do nothing. Call them as often as you
 * like, it is drawn when it changes. minute of the day, -1 = the time is not known.
 * name NULL or "": nothing plays. */
void cart_ui_lvgl_clock(cart_ui_lvgl_t *ui, int32_t minute);
void cart_ui_lvgl_playing(cart_ui_lvgl_t *ui, const char *name);

/* Waves with a connection, an aeroplane without, nothing where there is no radio. In
 * the status bar only. */
typedef enum { CART_UI_LVGL_NO_RADIO = 0, CART_UI_LVGL_OFFLINE, CART_UI_LVGL_ONLINE } cart_ui_lvgl_network_t;
void cart_ui_lvgl_network(cart_ui_lvgl_t *ui, cart_ui_lvgl_network_t now);

/* The battery in the status bar, or at the right end of a title at the upper edge,
 * with a word before it, which may be NULL. Over 100: there is none. */
void cart_ui_lvgl_battery(cart_ui_lvgl_t *ui, uint32_t percent, const char *note);

/* The host's own screen over everything, for when no application can run.
 * NULL title removes it. */
void cart_ui_lvgl_notice(cart_ui_lvgl_t *ui, const char *title, const char *text);

/* CART_UI_PROP_SCENE of the Screen in front, for the keys. "" while anything lies over
 * it: a sheet, a panel, a card or the notice of the host. */
const char *cart_ui_lvgl_scene(const cart_ui_lvgl_t *ui);

/* CART_UI_PROP_CLEAR_EVERY of the Screen in front, for the host of electronic paper. */
uint32_t cart_ui_lvgl_clear_every(const cart_ui_lvgl_t *ui);

/* ---- For replay and tests ---- */
/* Centre of the first visible text that contains needle, notice included. */
bool cart_ui_lvgl_find(cart_ui_lvgl_t *ui, const char *needle, int32_t *out_x, int32_t *out_y);

typedef struct {
    uint32_t nodes;
    size_t   app_bytes;    /* LVGL memory of the application's widgets now */
    size_t   app_estimate; /* never below app_bytes */
    size_t   base_bytes;   /* everything else LVGL holds */
} cart_ui_lvgl_stats_t;
/* Whether the control with the focus shows a text that contains needle. */
bool cart_ui_lvgl_focused(const cart_ui_lvgl_t *ui, const char *needle);
void cart_ui_lvgl_stats(const cart_ui_lvgl_t *ui, cart_ui_lvgl_stats_t *out);

#endif /* CARTOS_UI_LVGL_H */
