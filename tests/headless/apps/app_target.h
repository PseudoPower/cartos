#ifndef APP_TARGET_H
#define APP_TARGET_H

#include "cart_guest.h"

/* Reports START as TARGET_START: grant u32, bind result of reader v1 i32, then
 * the launch arguments. Any KEY exits. */
enum { TARGET_START = 200 };

extern const cart_native_app_entry_t app_target;

#endif
