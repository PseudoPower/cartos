#ifndef CARTOS_SCENE_H
#define CARTOS_SCENE_H

/* What a key can stand for, and the scenes in which that may differ. A scene is a
 * situation such as reading. An application names its scenes in the manifest, along
 * with what only they can do, and says which one a Screen is with CART_UI_PROP_SCENE.
 * Two applications that name the same scene share what a person chose for it. */
#include "cart_abi_types.h"

/* One numbering for all of them. The numbers are kept on devices: new ones go at the
 * end of their range, and none is ever used again for something else.
 *   1..63     CART_KEY_*
 *   64..127   of scenes, from the manifest; the first are in cart_reader_tap_t
 *   128..254  of the system, which carries them out: none reaches an application */
typedef enum {
    CART_ACTION_NONE        = 0,
    CART_ACTION_SCENE_FIRST = 64,
    CART_ACTION_SCENE_LAST  = 127,
    CART_ACTION_HOME        = 128,
    CART_ACTION_VOLUME_UP   = 129,
    CART_ACTION_VOLUME_DOWN = 130,
    CART_ACTION_LIGHT_UP    = 131, /* in front of paper, or of a screen that shines */
    CART_ACTION_LIGHT_DOWN  = 132,
    CART_ACTION_SCREEN      = 133, /* off, or on again */
    CART_ACTION_SLEEP       = 134,
    CART_ACTION_POWER_OFF   = 135,
    CART_ACTION_SOFT        = 144, /* to 148: the buttons of the key bar, from the left */
    CART_ACTION_UNSET       = 255  /* nothing was chosen */
} cart_action_t;
#define CART_ACTION_SOFT_KEYS 5u

#define CART_SCENE_ID_MAX   16u /* including NUL */
#define CART_SCENE_NAME_MAX 24u /* UTF-8, including NUL; also of an action */
#define CART_SCENE_ACTIONS  8u
#define CART_APP_SCENES     4u  /* in one manifest */

typedef struct {
    uint8_t id; /* CART_ACTION_SCENE_FIRST.. */
    char    name[CART_SCENE_NAME_MAX];
} cart_scene_action_t;

typedef struct {
    char                id[CART_SCENE_ID_MAX];
    char                name[CART_SCENE_NAME_MAX];
    uint8_t             count;
    cart_scene_action_t action[CART_SCENE_ACTIONS];
} cart_scene_t;

typedef struct {
    const cart_scene_t *scene;
    uint8_t             count;
} cart_scene_list_t;

#endif /* CARTOS_SCENE_H */
