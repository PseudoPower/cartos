#include "app_math.h"
#include "cart_abi_wire.h"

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
    if (ev->type != CART_EV_KEY) return CART_APP_WAIT;
    const uint64_t big = (uint64_t)ev->arg0 * 0x100000007u + (uint64_t)(int64_t)ev->arg1;
    const double d = (double)ev->arg0 / 3.0 + (double)ev->arg1;
    const float f = (float)ev->arg1 * 1.5f;
    uint8_t out[32];
    cart_wr_t w = cart_wr_init(out, sizeof(out));
    cart_wr_u32(&w, (uint32_t)(big / 1000003u));
    cart_wr_u32(&w, (uint32_t)(big % 1000003u));
    cart_wr_i32(&w, (int32_t)((int64_t)big / -7));
    cart_wr_i32(&w, (int32_t)d);
    cart_wr_u32(&w, (uint32_t)((d - (double)(int32_t)d) * 1000000.0 + 1000000.0));
    cart_wr_i32(&w, (int32_t)f);
    return !w.bad && cart_svc_call(s->probe, MATH_RESULT, out, w.len, NULL, NULL) == CART_OK
               ? CART_APP_WAIT : CART_APP_FAIL;
}

const cart_app_entry_t app_math = {sizeof(state_t), on_event};
