#ifndef CARTOS_TEST_APP_BAD_H
#define CARTOS_TEST_APP_BAD_H

#include "cart_guest.h"

extern const cart_app_entry_t app_crash; /* fails at once */
extern const cart_app_entry_t app_quits; /* leaves at once */
extern const cart_app_entry_t app_huge;  /* wants 64 MiB of state */

#define APP_HUGE_BYTES (64u * 1024u * 1024u)

#endif
