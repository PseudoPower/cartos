#include "cart_ui.h"

void cart_ui_init(cart_ui_t *ui, uint16_t svc_id, uint8_t *buf, size_t cap)
{
    const size_t usable = cap < CART_UI_BATCH_MAX ? cap : CART_UI_BATCH_MAX;
    *ui = (cart_ui_t){.w = cart_wr_init(buf, usable), .svc_id = svc_id};
}

uint32_t cart_ui_add(cart_ui_t *ui, cart_ui_kind_t kind, uint32_t parent)
{
    cart_ui_put_create(&ui->w, ++ui->last_id, kind, parent);
    return ui->last_id;
}

void cart_ui_text(cart_ui_t *ui, uint32_t node, cart_ui_prop_t prop, const char *text)
{
    cart_ui_put_text(&ui->w, node, prop, text, text ? strlen(text) : 0u);
}

void cart_ui_set(cart_ui_t *ui, uint32_t node, cart_ui_prop_t prop, uint32_t value)
{
    cart_ui_put_value(&ui->w, node, prop, value);
}

void cart_ui_move(cart_ui_t *ui, uint32_t node, uint32_t parent, uint32_t index)
{
    cart_ui_put_move(&ui->w, node, parent, index);
}

void cart_ui_remove(cart_ui_t *ui, uint32_t node) { cart_ui_put_remove(&ui->w, node); }

cart_err_t cart_ui_commit(cart_ui_t *ui, cart_refresh_hint_t hint)
{
    cart_ui_put_commit(&ui->w, hint);
    const cart_err_t err = ui->w.bad ? CART_ERR_OVERFLOW
                                     : cart_svc_call(ui->svc_id, CART_UI_OP_APPLY_BATCH, ui->w.buf,
                                                     ui->w.len, NULL, NULL);
    ui->w = cart_wr_init(ui->w.buf, ui->w.cap);
    return err;
}

cart_err_t cart_ui_metrics(const cart_ui_t *ui, cart_ui_metrics_t *out)
{
    if (!ui || !out) return CART_ERR_INVALID;
    uint8_t resp[CART_UI_METRICS_SIZE];
    size_t len = sizeof(resp);
    const cart_err_t err = cart_svc_call(ui->svc_id, CART_UI_OP_GET_METRICS, NULL, 0u, resp, &len);
    if (err != CART_OK) return err;
    return len <= sizeof(resp) && cart_ui_metrics_decode(resp, len, out) ? CART_OK : CART_ERR_FAULT;
}

cart_err_t cart_ui_size(const cart_ui_t *ui, uint32_t node,
                        uint16_t *out_width, uint16_t *out_height)
{
    if (!ui || !out_width || !out_height || node == 0u) return CART_ERR_INVALID;
    uint8_t req[CART_UI_SIZE_REQ_SIZE];
    uint8_t resp[CART_UI_SIZE_RESP_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_ui_size_req_encode(&w, node);
    size_t len = sizeof(resp);
    const cart_err_t err = cart_svc_call(ui->svc_id, CART_UI_OP_GET_SIZE, req, w.len, resp, &len);
    if (err != CART_OK) return err;
    return len <= sizeof(resp) && cart_ui_size_decode(resp, len, out_width, out_height)
               ? CART_OK : CART_ERR_FAULT;
}

cart_err_t cart_ui_get_text(const cart_ui_t *ui, uint32_t node, char *out, size_t cap)
{
    if (!ui || !out || cap == 0u || node == 0u) return CART_ERR_INVALID;
    uint8_t req[CART_UI_SIZE_REQ_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_ui_size_req_encode(&w, node);
    size_t len = cap - 1u;
    out[0] = '\0';
    const cart_err_t err = cart_svc_call(ui->svc_id, CART_UI_OP_GET_TEXT, req, w.len, (uint8_t *)out, &len);
    if (err != CART_OK) return err;
    if (len >= cap) return CART_ERR_FAULT;
    out[len] = '\0';
    return CART_OK;
}

cart_err_t cart_ui_full_screen(const cart_ui_t *ui, const bool *choose, bool *out_on)
{
    if (!ui || !out_on) return CART_ERR_INVALID;
    uint8_t req[CART_UI_FULL_SIZE], resp[CART_UI_FULL_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    if (choose) cart_wr_u32(&w, *choose ? 1u : 0u);
    size_t len = sizeof(resp);
    const cart_err_t err = cart_svc_call(ui->svc_id, CART_UI_OP_FULL_SCREEN, req, w.len, resp, &len);
    if (err != CART_OK) return err;
    return len <= sizeof(resp) && cart_ui_full_decode(resp, len, out_on) ? CART_OK : CART_ERR_FAULT;
}

cart_err_t cart_ui_surface(const cart_ui_t *ui, uint8_t *buf, size_t cap, uint16_t width,
                           uint16_t height, uint16_t stride, cart_pixel_fmt_t fmt,
                           cart_refresh_hint_t hint, cart_handle_t *out)
{
    if (!ui || !buf || !out || fmt < CART_PIX_I1 || fmt > CART_PIX_RGBA8888 ||
        (uint32_t)hint > CART_REFRESH_FULL) return CART_ERR_INVALID;
    *out = CART_HANDLE_INVALID;
    const size_t bytes = (size_t)stride * height;
    if (cap < CART_UI_SURFACE_HEAD_SIZE || bytes > cap - CART_UI_SURFACE_HEAD_SIZE) return CART_ERR_OVERFLOW;
    cart_wr_t w = cart_wr_init(buf, cap);
    const cart_ui_surface_head_t head = {width, height, stride, fmt, hint};
    cart_ui_surface_head_encode(&w, &head);
    uint8_t resp[CART_UI_SURFACE_RESP_SIZE];
    size_t len = sizeof(resp);
    const cart_err_t err = cart_svc_call(ui->svc_id, CART_UI_OP_SURFACE, buf, w.len + bytes, resp, &len);
    if (err != CART_OK) return err;
    if (len != sizeof(resp)) return CART_ERR_FAULT;
    cart_rd_t r = cart_rd_init(resp, len);
    *out = cart_rd_u32(&r);
    return *out == CART_HANDLE_INVALID ? CART_ERR_FAULT : CART_OK;
}
