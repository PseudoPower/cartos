#ifndef APP_SCRIPT_H
#define APP_SCRIPT_H

#include "cart_guest.h"

/* Obeys KEY commands and reports every call to "probe" v1:
 * op = event type (0 on resume), data[0] = calls so far in this launch,
 * data[1] = 1 if the state was clean on START. */
enum {
    SCRIPT_NOP = 0, SCRIPT_LAUNCH_B = 1, SCRIPT_EXIT = 2, SCRIPT_FAIL = 3,
    SCRIPT_MORE_TWICE = 4, SCRIPT_BAD_RESULT = 5, SCRIPT_LAUNCH_UNKNOWN = 6,
    SCRIPT_LOG = 7, /* a short message, then one of 300 bytes of U+4E00 */
    SCRIPT_LOG_BAD_POINTER = 8 /* five bytes from NULL */
};

extern const cart_app_entry_t app_script;

#endif
