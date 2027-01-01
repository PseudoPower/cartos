#ifndef APP_AUDIO_H
#define APP_AUDIO_H

#include "cart_guest.h"

/* Reports GET_STATE on START (AUDIO_STATE) and every audio event (AUDIO_EVENT +
 * kind), both as wire state. KEY: see enum; results go out as AUDIO_RESULT i32. */
enum { AUDIO_STATE = 300, AUDIO_EVENT = 310, AUDIO_RESULT = 320 };
enum { AUDIO_KEY_EXIT = 0, AUDIO_KEY_PLAY = 1, AUDIO_KEY_PAUSE = 2, AUDIO_KEY_RESUME = 3,
       AUDIO_KEY_STOP = 4, AUDIO_KEY_SEEK_500 = 5, AUDIO_KEY_VOLUME_80 = 6 };

extern const cart_native_app_entry_t app_audio;

#endif
