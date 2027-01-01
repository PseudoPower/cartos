#ifndef APP_LAUNCHER_H
#define APP_LAUNCHER_H

#include "cart_guest.h"

/* Headless Launcher: on START lists the catalog two items at a time and reports
 * every item (LAUNCHER_ITEM, wire form). KEY arg0 = item index launches it with
 * the 64-byte pattern 0,1,2... LAUNCH_FAILED is reported with its payload. */
enum { LAUNCHER_ITEM = 100, LAUNCHER_LISTED = 101, LAUNCHER_FAILED = 102, LAUNCHER_PAUSED = 103 };

extern const cart_native_app_entry_t app_launcher;

#endif
