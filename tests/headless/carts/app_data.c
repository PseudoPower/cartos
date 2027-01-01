/* Writable globals, which only a .cart may have: loaded from the file and zeroed
 * at every launch. Lives here because tests/headless/apps forbids them. */
#include "cart_guest.h"
#include <string.h>

static uint8_t  letters[7] = "abcdef";
static uint64_t wide = 0x1122334455667788u;
static uint32_t zero[3];

typedef struct {
    uint16_t probe;
} state_t;

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev || (ev->type != CART_EV_APP_START && ev->type != CART_EV_KEY)) return CART_APP_WAIT;
    if (ev->type == CART_EV_APP_START && cart_svc_bind("probe", 1u, &s->probe) != CART_OK) {
        return CART_APP_FAIL;
    }
    uint8_t out[12] = {0};
    memcpy(out, letters, 7u);
    out[7] = (uint8_t)(wide >> 56);
    memcpy(out + 8, &zero[2], 4u);
    ++letters[0];
    wide <<= 8;
    --zero[2];
    return cart_svc_call(s->probe, ev->type, out, sizeof(out), NULL, NULL) == CART_OK ? CART_APP_WAIT
                                                                                    : CART_APP_FAIL;
}

const cart_app_entry_t app_data = {sizeof(state_t), on_event};
