#ifndef CARTOS_MOD_KEYS_H
#define CARTOS_MOD_KEYS_H

/* Keys: tells a short press from a long one, looks up what that means where the person
 * is, and hands the action to the host. Knows neither pictures nor pins. A board
 * describes its keys in a constant table and reports only that one went down or up.
 *
 * What a press means, the first of these there is:
 *   chosen by the person for the scene in front
 *   chosen by the person for everything
 *   the board's own for that scene
 *   the board's own
 *
 * A key whose long press means something else acts when it is let go; every other one
 * as soon as it goes down. Volume, light and arrows go on while their key is held. With
 * the same action for both presses that begins at once, without a wait in between.
 * A motor can let the person feel that a press counts, and that it has become a long one.
 * Also keys v1, where the person may change them. Main thread only. */
#include "cart_host.h"
#include "cart_keys_v1.h"
#include "cart_scenes.h"

#define MOD_KEYS_MAX     32u /* of one device */
#define MOD_KEYS_CHOSEN  48u /* by a person, in all scenes */
#define MOD_KEYS_BYTES   (8u + MOD_KEYS_CHOSEN * (5u + CART_SCENE_ID_MAX)) /* kept, at most */
#define MOD_KEYS_HOLD_MS   500u
#define MOD_KEYS_REPEAT_MS 200u

typedef struct {
    uint16_t    id;        /* kept on the device: never used again for another key */
    const char *name;      /* for the person, as in "屏幕下方中间键" */
    uint8_t     place;     /* cart_keys_place_t */
    uint8_t     flags;     /* cart_keys_flag_t */
    uint8_t     action[2]; /* cart_action_t or CART_KEY_*, by cart_keys_press_t */
} mod_keys_key_t;

typedef struct {
    const char *scene;
    uint16_t    key;
    uint8_t     action[2]; /* CART_ACTION_UNSET: as everywhere */
} mod_keys_scene_t;

typedef struct {
    const mod_keys_key_t   *key;
    uint8_t                 count;
    const mod_keys_scene_t *scene;
    uint8_t                 scenes;
    uint16_t                hold_ms, repeat_ms; /* 0 = as above */
} mod_keys_device_t;

typedef struct {
    const cart_sys_hal_t    *sys;     /* copied */
    const mod_keys_device_t *device;  /* stays */
    uint32_t                 missing; /* bit n: this model has not got the nth key */
    bool                     changeable; /* by the person, through keys v1 */
    bool                     light;   /* there is one to change */
    cart_scenes_t            scenes;  /* of the applications; may grow later */
    void                    *ctx;
    const char            *(*scene)(void *ctx); /* in front; NULL or "" = none. NULL: there are none */
    /* CART_ACTION_NONE for a key that means nothing here, so that it can still light up a screen. */
    void                   (*act)(void *ctx, uint32_t action);
    /* A key went down that means something, or what it means held begins. Not again while
     * that goes on. Comes before act. May be NULL. */
    void                   (*felt)(void *ctx);
    /* What the person chose, as bytes. 0 if there is nothing. Either may be NULL. */
    size_t                 (*load)(void *ctx, uint8_t *buf, size_t cap);
    void                   (*save)(void *ctx, const uint8_t *buf, size_t len);
} mod_keys_cfg_t;

typedef struct mod_keys mod_keys_t;

cart_err_t     mod_keys_create(const mod_keys_cfg_t *cfg, mod_keys_t **out);
void           mod_keys_destroy(mod_keys_t *m);
cart_service_t mod_keys_service(mod_keys_t *m);

/* at_us is when it happened, by the clock of sys, and 0 if the board does not know.
 * Then a press that is over before mod_keys_tick() is short, however late it is heard
 * of. So report everything there is before a tick. An up without a down is ignored. */
void     mod_keys_down(mod_keys_t *m, uint16_t key, uint64_t at_us);
void     mod_keys_up(mod_keys_t *m, uint16_t key, uint64_t at_us);
/* The board has timed it itself. */
void     mod_keys_long(mod_keys_t *m, uint16_t key);
/* A short press, all at once. */
void     mod_keys_tap(mod_keys_t *m, uint16_t key);
/* Whatever is held means nothing any more. act may call it too. */
void     mod_keys_cancel(mod_keys_t *m);
/* Long presses. Returns milliseconds until the next can be one, UINT32_MAX for never. */
uint32_t mod_keys_tick(mod_keys_t *m);

/* What a press would mean in a scene, "" = without one. CART_ACTION_NONE for an unknown key. */
uint32_t mod_keys_action(mod_keys_t *m, const char *scene, uint16_t key, cart_keys_press_t press);
/* As SET and RESET of keys v1. */
cart_err_t mod_keys_set(mod_keys_t *m, const char *scene, uint16_t key, cart_keys_press_t press, uint32_t action,
                        cart_keys_answer_t *out);
cart_err_t mod_keys_reset(mod_keys_t *m, cart_keys_answer_t *out);

#endif /* CARTOS_MOD_KEYS_H */
