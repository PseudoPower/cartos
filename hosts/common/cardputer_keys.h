#ifndef CARTOS_CARDPUTER_KEYS_H
#define CARTOS_CARDPUTER_KEYS_H

/* The keyboard of a Cardputer-Adv. A key is the character on it, with CARDPUTER_FN
 * if Fn was held. With the screen off the scene is "dark": then the three keys in the
 * middle below it are for the music. */
#include "mod_keys.h"

#define CARDPUTER_ENTER     '\n'
#define CARDPUTER_TAB       '\t'
#define CARDPUTER_BACKSPACE '\b'
#define CARDPUTER_G0        '\x03'
#define CARDPUTER_FN        0x80u
#define CARDPUTER_DARK      "dark"

extern const mod_keys_device_t cardputer_keys;

#endif /* CARTOS_CARDPUTER_KEYS_H */
