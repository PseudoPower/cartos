#include "app_zero.h"

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    uint16_t probe;
    const uint8_t seen = state ? 1u : 0u;
    if (cart_svc_bind("probe", 1u, &probe) != CART_OK) return CART_APP_FAIL;
    if (cart_svc_call(probe, ev ? ev->type : 0u, &seen, 1u, NULL, NULL) != CART_OK) {
        return CART_APP_FAIL;
    }
    if (state) return CART_APP_FAIL;
    if (ev && ev->type == CART_EV_KEY && ev->arg0 == ZERO_MORE) return CART_APP_MORE;
    return CART_APP_WAIT;
}

const cart_app_entry_t app_zero = {0u, on_event};
