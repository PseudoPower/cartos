#ifndef APP_ECHO_H
#define APP_ECHO_H

#include "cart_guest.h"

/* Forwards every UI and KEY event to "probe" v1: op = event type,
 * data = arg0, arg1, payload. KEY ECHO_LAUNCH_B starts "b". */
enum { ECHO_LAUNCH_B = 100 };
extern const cart_native_app_entry_t app_echo;

#endif
