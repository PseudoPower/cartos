#ifndef CARTOS_TEST_DRIVER_H
#define CARTOS_TEST_DRIVER_H

/* Makes service calls the way an application does: from a guest, with real
 * request slots and handles. The test sets a call up, the guest "home" or "b"
 * carries it out and records what comes back. */
#include "hl_env.h"

extern const cart_registry_t drv_registry; /* "home" and "b" */

typedef struct {
    bool          done;
    uint32_t      req_id;
    cart_err_t    err;
    cart_handle_t handle;
    uint8_t       payload[CART_EVENT_INLINE_MAX];
    size_t        len;
} drv_result_t;

void       drv_begin(hl_env_t *env, const char *service); /* before hl_start */
cart_err_t drv_call(uint16_t op, const uint8_t *req, size_t len, uint8_t *resp, size_t *resp_len);
/* slot 0..7 receives the answer. */
cart_err_t drv_start(uint32_t slot, uint16_t op, const uint8_t *req, size_t len);
const drv_result_t *drv_result(uint32_t slot);
void       drv_drop(cart_handle_t h);
void       drv_launch(const char *app_id);
uint32_t   drv_events(uint16_t type); /* CART_EV_SERVICE and the like since drv_begin */
const cart_event_t *drv_last(uint16_t type);

#endif
