/* Fixture: writable static survives a native relaunch. Must be rejected. */
#include "cart_guest.h"

int app_bad_global(void);
int app_bad_global(void)
{
    static int launches;
    return ++launches;
}
