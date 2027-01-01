#ifndef CARTOS_GUEST_H
#define CARTOS_GUEST_H

/* The only platform header a cartridge needs. Native builds link these calls to
 * the native runtime, .cart builds to RV32IM ecalls. Application code stays the same. */
#include "cart_abi_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CART_GUEST_ABI_VERSION 1u

typedef enum {
    CART_APP_WAIT = 0, /* event handled */
    CART_APP_MORE = 1, /* yield; called again with NULL on a later pump */
    CART_APP_EXIT = 2, /* leave normally */
    CART_APP_FAIL = 3  /* unrecoverable; Host falls back */
} cart_app_result_t;

/* `state` is zeroed on every launch and gone after unload. It is NULL when
 * `state_bytes` is 0. Keep all mutable data there: writable globals would
 * survive a native relaunch but not a VM one.
 * `ev` is NULL when resuming after CART_APP_MORE, and is borrowed for the call.
 * Return promptly, native code cannot be preempted. */
typedef struct {
    uint32_t state_bytes;
    cart_app_result_t (*on_event)(void *state, const cart_event_t *ev);
} cart_app_entry_t;

/* The 7 core primitives. Valid only inside on_event, otherwise CART_ERR_STALE. */
cart_err_t cart_svc_bind(const char *name, uint16_t major_ver, uint16_t *out_id);
cart_err_t cart_svc_call(uint16_t svc_id, uint16_t op, const uint8_t *req, size_t req_len,
                         uint8_t *resp, size_t *resp_io_len);
cart_err_t cart_svc_start(uint16_t svc_id, uint16_t op, const uint8_t *req, size_t req_len,
                          uint32_t *out_req_id);
cart_err_t cart_handle_drop(cart_handle_t h);
cart_err_t cart_blob_read(cart_handle_t blob, uint32_t offset, uint8_t *dst, size_t *io_len,
                          uint32_t *out_total_len);
cart_err_t cart_launch_app(const char *app_id, const uint8_t *args, size_t args_len);
void       cart_log_msg(int level, const char *msg, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* CARTOS_GUEST_H */
