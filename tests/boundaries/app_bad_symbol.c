/* Fixture: declares a Core function by hand. Must be rejected. */
#include "cart_guest.h"

struct cart_host;
void cart_host_mark_ui_dirty(struct cart_host *host);
void app_bad_symbol(struct cart_host *host);
void app_bad_symbol(struct cart_host *host) { cart_host_mark_ui_dirty(host); }
