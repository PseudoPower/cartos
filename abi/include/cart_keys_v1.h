#ifndef CARTOS_KEYS_V1_H
#define CARTOS_KEYS_V1_H

/* keys v1: the keys of this device and what a person wants them to do. Only where
 * they can be changed; there is nothing to hear from it. Actions are numbers as in
 * cart_scene.h. A scene is its ID, "" stands for everything that has none.
 *
 *   SCENE   index:u32                          -> cart_keys_scene_t, "" comes first
 *   KEY     index:u32 scene:char[16]           -> cart_keys_key_t
 *   ACTION  index:u32 scene:char[16]           -> cart_keys_action_t, to choose from
 *   SET     scene:char[16] key:u16 press:u8 action:u8 -> cart_keys_answer_t
 *   RESET   ""                                 -> cart_keys_answer_t
 *
 * The first three answer CART_ERR_NOT_FOUND behind the last one. SET with
 * CART_ACTION_UNSET takes back what was chosen. A device keeps at least one key to go
 * back and one to the desktop in every scene: a change that takes the last is refused,
 * and the answer says what would be missing and where. RESET is for all scenes. */
#include "cart_abi_wire.h"
#include "cart_scene.h"

#define CART_KEYS_SERVICE "keys"
#define CART_KEYS_VERSION 1u

enum { CART_KEYS_OP_SCENE = 1, CART_KEYS_OP_KEY = 2, CART_KEYS_OP_ACTION = 3, CART_KEYS_OP_SET = 4,
       CART_KEYS_OP_RESET = 5 };

#define CART_KEYS_NAME_MAX 32u /* including NUL */

typedef enum { CART_KEYS_SHORT = 0, CART_KEYS_LONG = 1 } cart_keys_press_t;

typedef enum {
    CART_KEYS_HOLDS = 1, /* a long press can mean something else */
    CART_KEYS_FIXED = 2, /* cannot be changed */
    CART_KEYS_TAKEN = 4  /* a long press belongs to the device itself */
} cart_keys_flag_t;

typedef enum {
    CART_KEYS_KEYBOARD = 0, CART_KEYS_BELOW = 1 /* the screen */, CART_KEYS_RIGHT = 2 /* side */, CART_KEYS_BACK = 3
} cart_keys_place_t;

typedef struct {
    char id[CART_SCENE_ID_MAX];
    char name[CART_SCENE_NAME_MAX];
} cart_keys_scene_t;

typedef struct {
    uint16_t id;
    uint8_t  place;
    uint8_t  flags;
    uint8_t  action[2];  /* in effect, by cart_keys_press_t */
    uint8_t  chosen[2];  /* for this very scene, or CART_ACTION_UNSET */
    char     name[CART_KEYS_NAME_MAX];
    char     does[2][CART_SCENE_NAME_MAX];
} cart_keys_key_t;

typedef struct {
    uint8_t id;
    char    name[CART_SCENE_NAME_MAX];
} cart_keys_action_t;

typedef enum { CART_KEYS_DONE = 0, CART_KEYS_NO_BACK = 1, CART_KEYS_NO_HOME = 2 } cart_keys_result_t;

typedef struct {
    uint8_t result;
    char    scene[CART_SCENE_NAME_MAX]; /* where it would be missing */
} cart_keys_answer_t;

#define CART_KEYS_ASK_SIZE    (4u + CART_SCENE_ID_MAX)
#define CART_KEYS_SET_SIZE    (4u + CART_SCENE_ID_MAX)
#define CART_KEYS_SCENE_SIZE  (CART_SCENE_ID_MAX + CART_SCENE_NAME_MAX)
#define CART_KEYS_KEY_SIZE    (8u + CART_KEYS_NAME_MAX + 2u * CART_SCENE_NAME_MAX)
#define CART_KEYS_ACTION_SIZE (1u + CART_SCENE_NAME_MAX)
#define CART_KEYS_ANSWER_SIZE (1u + CART_SCENE_NAME_MAX)

static inline void cart_keys_ask_encode(cart_wr_t *w, uint32_t index, const char *scene)
{
    cart_wr_u32(w, index);
    cart_wr_str(w, scene, CART_SCENE_ID_MAX);
}

static inline bool cart_keys_ask_decode(const uint8_t *buf, size_t len, uint32_t *index, char scene[CART_SCENE_ID_MAX])
{
    cart_rd_t r = cart_rd_init(buf, len);
    *index = cart_rd_u32(&r);
    cart_rd_str(&r, scene, CART_SCENE_ID_MAX);
    return cart_rd_done(&r);
}

static inline void cart_keys_set_encode(cart_wr_t *w, const char *scene, uint16_t key, uint8_t press, uint8_t action)
{
    cart_wr_str(w, scene, CART_SCENE_ID_MAX);
    cart_wr_u16(w, key);
    cart_wr_u8(w, press);
    cart_wr_u8(w, action);
}

static inline bool cart_keys_set_decode(const uint8_t *buf, size_t len, char scene[CART_SCENE_ID_MAX], uint16_t *key,
                                        uint8_t *press, uint8_t *action)
{
    cart_rd_t r = cart_rd_init(buf, len);
    cart_rd_str(&r, scene, CART_SCENE_ID_MAX);
    *key = cart_rd_u16(&r);
    *press = cart_rd_u8(&r);
    *action = cart_rd_u8(&r);
    return cart_rd_done(&r) && *press <= CART_KEYS_LONG;
}

static inline void cart_keys_scene_encode(cart_wr_t *w, const cart_keys_scene_t *s)
{
    cart_wr_str(w, s->id, sizeof(s->id));
    cart_wr_str(w, s->name, sizeof(s->name));
}

static inline bool cart_keys_scene_decode(const uint8_t *buf, size_t len, cart_keys_scene_t *s)
{
    cart_rd_t r = cart_rd_init(buf, len);
    cart_rd_str(&r, s->id, sizeof(s->id));
    cart_rd_str(&r, s->name, sizeof(s->name));
    return cart_rd_done(&r);
}

static inline void cart_keys_key_encode(cart_wr_t *w, const cart_keys_key_t *k)
{
    cart_wr_u16(w, k->id);
    cart_wr_u8(w, k->place);
    cart_wr_u8(w, k->flags);
    cart_wr_bytes(w, k->action, 2u);
    cart_wr_bytes(w, k->chosen, 2u);
    cart_wr_str(w, k->name, sizeof(k->name));
    for (uint32_t i = 0u; i < 2u; ++i) cart_wr_str(w, k->does[i], sizeof(k->does[i]));
}

static inline bool cart_keys_key_decode(const uint8_t *buf, size_t len, cart_keys_key_t *k)
{
    cart_rd_t r = cart_rd_init(buf, len);
    k->id = cart_rd_u16(&r);
    k->place = cart_rd_u8(&r);
    k->flags = cart_rd_u8(&r);
    cart_rd_bytes(&r, k->action, 2u);
    cart_rd_bytes(&r, k->chosen, 2u);
    cart_rd_str(&r, k->name, sizeof(k->name));
    for (uint32_t i = 0u; i < 2u; ++i) cart_rd_str(&r, k->does[i], sizeof(k->does[i]));
    return cart_rd_done(&r);
}

/* An action, and an answer: a number and a name. */
static inline void cart_keys_named_encode(cart_wr_t *w, uint8_t id, const char *name)
{
    cart_wr_u8(w, id);
    cart_wr_str(w, name, CART_SCENE_NAME_MAX);
}

static inline bool cart_keys_named_decode(const uint8_t *buf, size_t len, uint8_t *id, char name[CART_SCENE_NAME_MAX])
{
    cart_rd_t r = cart_rd_init(buf, len);
    *id = cart_rd_u8(&r);
    cart_rd_str(&r, name, CART_SCENE_NAME_MAX);
    return cart_rd_done(&r);
}

#endif /* CARTOS_KEYS_V1_H */
