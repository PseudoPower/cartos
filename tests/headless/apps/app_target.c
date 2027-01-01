#include "app_target.h"
#include "cart_abi_wire.h"

typedef struct {
    uint16_t probe;
    uint16_t reader;
} state_t;

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev) return CART_APP_WAIT;
    if (ev->type == CART_EV_KEY) {
        if (ev->arg0 == 0u) return CART_APP_EXIT;
        return cart_svc_call(s->reader, (uint16_t)ev->arg0, NULL, 0u, NULL, NULL) == CART_OK
                   ? CART_APP_WAIT : CART_APP_FAIL;
    }
    if (ev->type != CART_EV_APP_START) return CART_APP_WAIT;

    if (cart_svc_bind("probe", 1u, &s->probe) != CART_OK) return CART_APP_FAIL;
    uint8_t out[8u + CART_LAUNCH_ARGS_MAX];
    cart_wr_t w = cart_wr_init(out, sizeof(out));
    cart_wr_u32(&w, ev->arg0);
    cart_wr_i32(&w, (int32_t)cart_svc_bind("reader", 1u, &s->reader));
    cart_wr_bytes(&w, ev->payload, ev->payload_len);
    return !w.bad && cart_svc_call(s->probe, TARGET_START, out, w.len, NULL, NULL) == CART_OK
               ? CART_APP_WAIT : CART_APP_FAIL;
}

const cart_native_app_entry_t app_target = {sizeof(state_t), on_event};
