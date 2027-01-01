#ifndef APP_ZERO_H
#define APP_ZERO_H

#include "cart_guest.h"

/* state_bytes is 0, so on_event must receive NULL. KEY arg0 1 asks for MORE. */
enum { ZERO_MORE = 1 };

extern const cart_app_entry_t app_zero;

#endif
