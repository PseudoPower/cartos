#include "app_bad.h"

static cart_app_result_t crash(void *state, const cart_event_t *ev)
{
    (void)state;
    (void)ev;
    cart_log_msg(CART_LOG_ERROR, "giving up", 9u);
    return CART_APP_FAIL;
}

static cart_app_result_t quits(void *state, const cart_event_t *ev)
{
    (void)state;
    (void)ev;
    return CART_APP_EXIT;
}

const cart_app_entry_t app_crash = {0u, crash};
const cart_app_entry_t app_quits = {0u, quits};
const cart_app_entry_t app_huge = {APP_HUGE_BYTES, quits};
