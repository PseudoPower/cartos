/* Fixture: Core source using a non-freestanding header. Must be rejected. */
#include "cart_host.h"
#include <stdio.h>

extern int core_bad_include;
