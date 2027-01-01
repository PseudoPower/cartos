#ifndef APP_ROGUE_H
#define APP_ROGUE_H

#include "cart_guest.h"

/* Misbehaves on KEY in every way a runner has to survive. Only ever built as a
 * .cart: as a native application it would take the test down with it. */
enum {
    ROGUE_LOOP = 1, ROGUE_LOOP_IN_PAUSE, ROGUE_MORE_FOREVER, ROGUE_CALL_FOREVER, ROGUE_WRITE_OUT,
    ROGUE_WRITE_CODE, ROGUE_READ_NULL, ROGUE_JUMP, ROGUE_STACK, ROGUE_BAD_BUFFER, ROGUE_LAST = ROGUE_BAD_BUFFER
};

extern const cart_app_entry_t app_rogue;

#endif
