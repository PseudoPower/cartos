#include "app_script.h"
#include <string.h>

typedef struct {
    uint16_t probe;
    uint8_t  calls;
    uint8_t  more_left;
    uint8_t  fill[300];
} state_t;

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    uint8_t clean = 1u;
    if (ev && ev->type == CART_EV_APP_START) {
        clean = s->calls == 0u && s->probe == 0u;
        for (size_t i = 0u; i < sizeof(s->fill); ++i) clean = clean && s->fill[i] == 0u;
        memset(s->fill, 0xFF, sizeof(s->fill));
        if (cart_svc_bind("probe", 1u, &s->probe) != CART_OK) return CART_APP_FAIL;
    }
    const uint8_t report[2] = {++s->calls, clean};
    if (cart_svc_call(s->probe, ev ? ev->type : 0u, report, sizeof(report), NULL, NULL) != CART_OK) {
        return CART_APP_FAIL;
    }

    if (!ev) return --s->more_left ? CART_APP_MORE : CART_APP_WAIT;
    if (ev->type != CART_EV_KEY) return CART_APP_WAIT;
    switch (ev->arg0) {
    case SCRIPT_LAUNCH_B:
        return cart_launch_app("b", NULL, 0u) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
    case SCRIPT_LAUNCH_UNKNOWN:
        return cart_launch_app("nobody", NULL, 0u) == CART_ERR_NOT_FOUND ? CART_APP_WAIT
                                                                        : CART_APP_FAIL;
    case SCRIPT_EXIT:       return CART_APP_EXIT;
    case SCRIPT_FAIL:       return CART_APP_FAIL;
    case SCRIPT_BAD_RESULT: return (cart_app_result_t)99;
    case SCRIPT_MORE_TWICE:
        s->more_left = 2u;
        return CART_APP_MORE;
    case SCRIPT_LOG:
        cart_log_msg(CART_LOG_WARN, "hi", 2u);
        for (size_t i = 0u; i < sizeof(s->fill); ++i) s->fill[i] = (uint8_t)"\xE4\xB8\x80"[i % 3u];
        cart_log_msg(CART_LOG_INFO, (const char *)s->fill, sizeof(s->fill));
        return CART_APP_WAIT;
    case SCRIPT_LOG_BAD_POINTER:
        cart_log_msg(CART_LOG_INFO, NULL, 5u);
        return CART_APP_WAIT;
    default: return CART_APP_WAIT;
    }
}

const cart_app_entry_t app_script = {sizeof(state_t), on_event};
