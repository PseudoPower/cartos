/* Phase 0 implementation of cart_guest.h: forward to the host bound for the
 * current step. Phase 1 replaces this file with RV32IM ecall stubs. */
#include "native_runner.h"

static _Thread_local cart_guest_ctx_t current;

cart_guest_ctx_t cart_guest_native_bind(cart_guest_ctx_t next)
{
    const cart_guest_ctx_t prev = current;
    current = next;
    return prev;
}

cart_err_t cart_svc_bind(const char *name, uint16_t major_ver, uint16_t *out_id)
{
    if (!current.ops) return CART_ERR_STALE;
    return current.ops->svc_bind(current.host, name, major_ver, out_id);
}

cart_err_t cart_svc_call(uint16_t svc_id, uint16_t op, const uint8_t *req, size_t req_len,
                         uint8_t *resp, size_t *resp_io_len)
{
    if (!current.ops) return CART_ERR_STALE;
    return current.ops->svc_call(current.host, svc_id, op, req, req_len, resp, resp_io_len);
}

cart_err_t cart_svc_start(uint16_t svc_id, uint16_t op, const uint8_t *req, size_t req_len,
                          uint32_t *out_req_id)
{
    if (!current.ops) return CART_ERR_STALE;
    return current.ops->svc_start(current.host, svc_id, op, req, req_len, out_req_id);
}

cart_err_t cart_handle_drop(cart_handle_t h)
{
    if (!current.ops) return CART_ERR_STALE;
    return current.ops->handle_drop(current.host, h);
}

cart_err_t cart_blob_read(cart_handle_t blob, uint32_t offset, uint8_t *dst, size_t *io_len,
                          uint32_t *out_total_len)
{
    if (!current.ops) return CART_ERR_STALE;
    return current.ops->blob_read(current.host, blob, offset, dst, io_len, out_total_len);
}

cart_err_t cart_launch_app(const char *app_id, const uint8_t *args, size_t args_len)
{
    if (!current.ops) return CART_ERR_STALE;
    return current.ops->launch_app(current.host, app_id, args, args_len);
}

void cart_log_msg(int level, const char *msg, size_t len)
{
    if (current.ops) current.ops->log_msg(current.host, level, msg, len);
}
