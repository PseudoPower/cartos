/* Fixture: everything an application may do. Must pass. */
#include "cart_guest.h"
#include <string.h>

typedef struct { uint8_t seen[8]; } state_t;

static const uint8_t table[4] = {1, 2, 3, 4};

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    memcpy(s->seen, table, sizeof(table));
    return ev && cart_launch_app("next", s->seen, 4u) == CART_OK ? CART_APP_EXIT : CART_APP_WAIT;
}

extern const cart_native_app_entry_t app_good;
const cart_native_app_entry_t app_good = {sizeof(state_t), on_event};
