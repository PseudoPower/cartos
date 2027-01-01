#ifndef CARTOS_SDK_CATALOG_H
#define CARTOS_SDK_CATALOG_H

#include "cart_catalog_v1.h"
#include "cart_guest.h"

/* Pages through catalog v1. `buf` belongs to the caller and backs the page
 * until the next fetch; CART_CATALOG_BUF(n) bytes hold n items.
 *
 *   uint32_t at = 0;
 *   do {
 *       if (cart_catalog_fetch(svc, at, 4, buf, sizeof(buf), &page) != CART_OK) ...
 *       while (cart_catalog_next(&page, &item)) ...
 *       at = page.head.next_offset;
 *   } while (!cart_catalog_last(&page)); */
#define CART_CATALOG_BUF(n) (CART_CATALOG_HEAD_SIZE + (n) * CART_CATALOG_ITEM_SIZE)

typedef struct {
    cart_catalog_head_t head;
    cart_rd_t           items;
} cart_catalog_page_t;

/* A malformed or non-advancing page is CART_ERR_FAULT, so the loop above ends. */
cart_err_t cart_catalog_fetch(uint16_t svc_id, uint32_t offset, uint16_t limit,
                              uint8_t *buf, size_t buf_len, cart_catalog_page_t *out);
bool cart_catalog_next(cart_catalog_page_t *page, cart_catalog_item_t *out);

static inline bool cart_catalog_last(const cart_catalog_page_t *page)
{
    return ((uint32_t)page->head.flags & CART_CATALOG_PAGE_END) != 0u;
}

#endif /* CARTOS_SDK_CATALOG_H */
