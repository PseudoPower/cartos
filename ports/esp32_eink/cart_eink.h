#ifndef CARTOS_EINK_H
#define CARTOS_EINK_H

/* Panel and input of a device with electronic paper, on the public headers of
 * eink_bsp. Which board it is, its size and its pixel format come from there.
 *
 * ui_lvgl draws into one frame in the panel's own format. Refreshing takes up to
 * seconds, so it happens in a task of its own: start a cart_esp32_worker with
 * cart_eink_work. Meanwhile the frame is that task's: call cart_ui_lvgl_tick()
 * only while cart_eink_ready(), and go on pumping the host. What changes until
 * then ends up in one picture. */
#include "cart_guard.h"
#include "cart_host.h"
#include "cart_panel.h"
#include "cart_soft_panel.h"
#include "cart_work.h"

#include "bsp_display.h"
#include "bsp_input.h"
#include "bsp_profile.h"

#include <stdatomic.h>

typedef struct {
    cart_sys_hal_t sys;      /* alloc_fn for the frame, if the display has none to lend */
    const bsp_board_profile_t *board;
    const bsp_display_t       *display; /* initialised */
    cart_notify_t  work;     /* wakes the task with cart_eink_work */
    cart_notify_t  done;     /* wakes the host: ready again */
    cart_guard_t   guard;    /* held while refreshing */
    uint16_t       clear_every; /* after so many pictures the next one that follows a
                                cart_eink_used() clears the traces of those before, 0 = never by itself */
} cart_eink_cfg_t;

typedef struct {
    cart_eink_cfg_t    cfg;
    cart_soft_panel_t  frame;  /* of the whole panel, also below the bezel */
    cart_panel_t       canvas; /* draws into frame */
    bsp_pixel_format_t fmt;
    bsp_refresh_mode_t mode;
    uint16_t           since_clear;
    uint8_t            every; /* what the application wants, see cart_eink_policy */
    bool               used;
    uint8_t            tries;
    bool               unsure; /* what the panel shows, after a failure */
    atomic_bool        busy;
    atomic_uint        shown, failed; /* pictures */
} cart_eink_t;

cart_err_t   cart_eink_init(cart_eink_t *e, const cart_eink_cfg_t *cfg);
cart_panel_t cart_eink_panel(cart_eink_t *e, uint32_t caps); /* without what the bezel covers */
bool         cart_eink_ready(const cart_eink_t *e);
uint32_t     cart_eink_work(void *eink); /* see cart_work.h */

/* CART_UI_PROP_CLEAR_EVERY of the application in front. Whatever it is, no more than
 * CART_EINK_MOST pictures follow each other without clearing, unless clear_every is 0. */
#define CART_EINK_MOST 120u
void         cart_eink_policy(cart_eink_t *e, uint32_t every);
void         cart_eink_used(cart_eink_t *e); /* the person did something: now it may blink */

/* A picture of the host's own in the middle of an otherwise white panel, for
 * when there is no application and maybe no ui_lvgl. 1 bit per pixel, MSB left,
 * 1 white, rows full bytes. NULL: white. Only while ready. */
cart_err_t cart_eink_show(cart_eink_t *e, const uint8_t *picture, uint16_t width, uint16_t height);

/* ---- Input. Any task puts events in, the host takes them out. ---- */
typedef struct {
    bool      touch;
    bool      pressed;
    int16_t   x, y; /* touch: on the canvas */
    bsp_key_t key;
} cart_eink_event_t;

#define CART_EINK_EVENTS 32u
typedef struct {
    cart_sys_hal_t    sys;    /* of its own: the lock. wake_host_fn is called for every event */
    bsp_panel_geometry_t geometry;
    cart_eink_event_t event[CART_EINK_EVENTS];
    uint32_t          first, count;
} cart_eink_input_t;

void cart_eink_input_init(cart_eink_input_t *in, const cart_sys_hal_t *sys, const bsp_board_profile_t *board);
/* A bsp_input_event_cb_t with the cart_eink_input_t as its context. */
void cart_eink_input_put(const bsp_input_event_t *event, void *input);
bool cart_eink_input_take(cart_eink_input_t *in, cart_eink_event_t *out);

/* CART_KEY_* for an application, 0 for keys that are the host's: power, boot,
 * volume and home. */
uint32_t cart_eink_key(bsp_key_t key);

#endif /* CARTOS_EINK_H */
