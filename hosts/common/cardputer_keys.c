#include "cardputer_keys.h"

#define LENGTH(a) (uint8_t)(sizeof(a) / sizeof((a)[0]))
#define ONCE(c, a)   {(c), NULL, CART_KEYS_KEYBOARD, 0u, {(a), CART_ACTION_NONE}}
#define REPEAT(c, a) {(c), NULL, CART_KEYS_KEYBOARD, CART_KEYS_HOLDS, {(a), (a)}}

/* Fn matters for - and = alone; the host leaves it out with the others. The arrows
 * are printed on ; , . and /. */
static const mod_keys_key_t keys[] = {
    ONCE('3', CART_ACTION_SOFT), ONCE('4', CART_ACTION_SOFT + 1), ONCE('5', CART_ACTION_SOFT + 2),
    ONCE('6', CART_ACTION_SOFT + 3), ONCE('7', CART_ACTION_SOFT + 4),
    REPEAT(';', CART_KEY_UP), REPEAT('.', CART_KEY_DOWN), REPEAT(',', CART_KEY_LEFT), REPEAT('/', CART_KEY_RIGHT),
    ONCE(CARDPUTER_ENTER, CART_KEY_SELECT), ONCE('`', CART_KEY_BACK), ONCE(CARDPUTER_BACKSPACE, CART_KEY_BACK),
    ONCE(' ', CART_KEY_MENU), ONCE(CARDPUTER_TAB, CART_KEY_MENU), /* play and pause */
    ONCE('[', CART_KEY_PREV), ONCE(']', CART_KEY_NEXT),
    REPEAT('-', CART_ACTION_VOLUME_DOWN), REPEAT('=', CART_ACTION_VOLUME_UP),
    REPEAT('-' | CARDPUTER_FN, CART_ACTION_LIGHT_DOWN), REPEAT('=' | CARDPUTER_FN, CART_ACTION_LIGHT_UP),
    ONCE(CARDPUTER_G0, CART_ACTION_SCREEN), ONCE('h', CART_ACTION_HOME)
};

static const mod_keys_scene_t dark[] = {
    {CARDPUTER_DARK, '4', {CART_KEY_PREV, CART_ACTION_NONE}},
    {CARDPUTER_DARK, '5', {CART_KEY_MENU, CART_ACTION_NONE}},
    {CARDPUTER_DARK, '6', {CART_KEY_NEXT, CART_ACTION_NONE}}
};

const mod_keys_device_t cardputer_keys = {
    .key = keys, .count = LENGTH(keys), .scene = dark, .scenes = LENGTH(dark), .hold_ms = 400u, .repeat_ms = 120u
};
