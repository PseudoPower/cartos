#ifndef APP_MATH_H
#define APP_MATH_H

#include "cart_guest.h"

/* Reports the results of 64-bit and floating-point arithmetic, which on RV32IM
 * comes from the compiler's runtime library. KEY: arg0 and arg1 are the input. */
enum { MATH_RESULT = 1 };

extern const cart_app_entry_t app_math;

#endif
