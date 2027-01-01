#ifndef APP_READER_H
#define APP_READER_H

#include "cart_guest.h"

/* A reading app made of SDK parts only. START builds Screen > (TopBar, Canvas)
 * and opens a book. The title always shows the view's status and last error. */
enum { READER_KEY_EXIT = 0, READER_KEY_STYLE = 1, READER_KEY_LAST_PAGE = 2,
       READER_KEY_CLOSE = 3, READER_KEY_OPEN = 4, READER_KEY_TOGGLE_BAR = 5,
       READER_KEY_STAGE_CLOSE = 6, READER_KEY_FLUSH_UI = 7, READER_KEY_YIELD_ONCE = 8 };

extern const cart_native_app_entry_t app_reader;

#endif
