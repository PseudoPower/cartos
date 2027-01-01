#include "app_rogue.h"

typedef struct {
    uint16_t probe;
    bool     more;
    bool     loop_in_pause;
} state_t;

static uint32_t dive(volatile uint32_t *up)
{
    volatile uint32_t here[16];
    here[0] = *up + 1u;
    if (here[0] == 0u) return 0u;
    return dive(here) + here[0];
}

static void spin(void)
{
    for (volatile uint32_t i = 0u;; ++i) {}
}

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev) return CART_APP_MORE;
    if (ev->type == CART_EV_APP_START) {
        return cart_svc_bind("probe", 1u, &s->probe) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
    }
    if (ev->type == CART_EV_APP_PAUSE && s->loop_in_pause) spin();
    if (ev->type != CART_EV_KEY) return CART_APP_WAIT;
    switch (ev->arg0) {
    case ROGUE_LOOP: spin(); break;
    case ROGUE_LOOP_IN_PAUSE:
        s->loop_in_pause = true;
        return cart_launch_app("home", NULL, 0u) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
    case ROGUE_MORE_FOREVER: return CART_APP_MORE;
    case ROGUE_CALL_FOREVER:
        for (;;) (void)cart_handle_drop(1u);
    case ROGUE_WRITE_OUT:
        for (volatile uint8_t *p = (volatile uint8_t *)state;; ++p) *p = 0xEEu;
    case ROGUE_WRITE_CODE: *(volatile uint32_t *)(uintptr_t)&app_rogue = 0u; break;
    case ROGUE_READ_NULL: return (cart_app_result_t)*(volatile uint8_t *)(uintptr_t)(ev->arg1);
    case ROGUE_JUMP: ((void (*)(void))(uintptr_t)state)(); break;
    case ROGUE_STACK: {
        volatile uint32_t top = 0u;
        return dive(&top) ? CART_APP_WAIT : CART_APP_EXIT;
    }
    case ROGUE_BAD_BUFFER: {
        uint8_t small[4] = {0};
        (void)cart_svc_call(s->probe, 1u, small, 1u << 20, NULL, NULL);
        break;
    }
    default: break;
    }
    return CART_APP_WAIT;
}

const cart_app_entry_t app_rogue = {sizeof(state_t), on_event};
