#include "app_echo.h"
#include <string.h>

typedef struct {
    uint16_t probe;
} state_t;

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev) return CART_APP_WAIT;
    if (ev->type == CART_EV_APP_START) {
        return cart_svc_bind("probe", 1u, &s->probe) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
    }
    if (ev->type == CART_EV_KEY && ev->arg0 == ECHO_LAUNCH_B) {
        return cart_launch_app("b", NULL, 0u) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
    }
    if (ev->type == CART_EV_UI || ev->type == CART_EV_KEY) {
        uint8_t data[8u + CART_EVENT_INLINE_MAX];
        memcpy(data, &ev->arg0, 4u);
        memcpy(data + 4, &ev->arg1, 4u);
        memcpy(data + 8, ev->payload, ev->payload_len);
        return cart_svc_call(s->probe, ev->type, data, 8u + (size_t)ev->payload_len, NULL, NULL) == CART_OK
                   ? CART_APP_WAIT : CART_APP_FAIL;
    }
    return CART_APP_WAIT;
}

const cart_native_app_entry_t app_echo = {sizeof(state_t), on_event};
