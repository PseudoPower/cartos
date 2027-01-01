#include "cart_catalog.h"

cart_err_t cart_catalog_fetch(uint16_t svc_id, uint32_t offset, uint16_t limit,
                              uint8_t *buf, size_t buf_len, cart_catalog_page_t *out)
{
    if (!out) return CART_ERR_INVALID;
    *out = (cart_catalog_page_t){0};
    if (limit == 0u) return CART_ERR_INVALID;

    uint8_t req[CART_CATALOG_REQ_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    const cart_catalog_req_t q = {offset, limit};
    cart_catalog_req_encode(&w, &q);

    size_t len = buf_len;
    const cart_err_t err = cart_svc_call(svc_id, CART_CATALOG_OP_LIST, req, sizeof(req), buf, &len);
    if (err != CART_OK) return err;

    cart_rd_t r = cart_rd_init(buf, len);
    cart_catalog_head_t h;
    if (len > buf_len || !cart_catalog_head_decode(&r, &h) || h.count > limit ||
        h.count > UINT32_MAX - offset || h.next_offset != offset + h.count ||
        r.len - r.pos != (size_t)h.count * CART_CATALOG_ITEM_SIZE ||
        (h.count == 0u && ((uint32_t)h.flags & CART_CATALOG_PAGE_END) == 0u)) {
        return CART_ERR_FAULT;
    }
    cart_rd_t check = r;
    cart_catalog_item_t it;
    for (uint16_t i = 0u; i < h.count; ++i) {
        if (!cart_catalog_item_decode(&check, &it)) return CART_ERR_FAULT;
    }
    out->head = h;
    out->items = r;
    return CART_OK;
}

bool cart_catalog_next(cart_catalog_page_t *page, cart_catalog_item_t *out)
{
    return page->items.pos < page->items.len && cart_catalog_item_decode(&page->items, out);
}
