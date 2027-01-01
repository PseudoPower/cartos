#ifndef CARTOS_CATALOG_V1_H
#define CARTOS_CATALOG_V1_H

/* catalog v1: read-only application directory. One synchronous operation.
 *
 * LIST request   offset:u32 limit:u16 reserved:u16                         8 B
 *      response  next_offset:u32 count:u16 flags:u16, then count items     8 B
 *      item      id[32] name[48] detail[24] expected:u32 actual:u32
 *                grant:u32 io_err:i32 reason:u16 optional_issues:u8 flags:u8
 *                                                                       124 B
 * Offsets count visible applications. An offset past the end is an empty last
 * page. limit 0 is CART_ERR_INVALID. A buffer that cannot hold even one of the
 * remaining items is CART_ERR_OVERFLOW; a larger one is filled as far as it goes. */
#include "cart_abi_wire.h"

#define CART_CATALOG_SERVICE "catalog"
#define CART_CATALOG_VERSION 1u

enum { CART_CATALOG_OP_LIST = 1 };

#define CART_CATALOG_REQ_SIZE  8u
#define CART_CATALOG_HEAD_SIZE 8u
#define CART_CATALOG_ITEM_SIZE 124u

enum { CART_CATALOG_PAGE_END = 1u << 0 };      /* head flags */
enum { CART_CATALOG_ITEM_DEGRADED = 1u << 0 }; /* grant is below the stated preference */

typedef struct {
    uint32_t offset;
    uint16_t limit;
} cart_catalog_req_t;

typedef struct {
    uint32_t next_offset;
    uint16_t count;
    uint16_t flags;
} cart_catalog_head_t;

/* reason is the first blocker, CART_PF_OK when the app can start. The other
 * diagnostic fields follow cart_launch_fail_payload_t. Launch checks again. */
typedef struct {
    char     id[CART_APP_ID_MAX];
    char     name[CART_APP_NAME_MAX];
    char     detail[CART_SVC_NAME_MAX];
    uint32_t expected;
    uint32_t actual;
    uint32_t grant_bytes;
    int32_t  io_err;
    uint16_t reason;
    uint8_t  optional_issues; /* unavailable optional services, saturating */
    uint8_t  flags;
} cart_catalog_item_t;

static inline void cart_catalog_req_encode(cart_wr_t *w, const cart_catalog_req_t *q)
{
    cart_wr_u32(w, q->offset);
    cart_wr_u16(w, q->limit);
    cart_wr_u16(w, 0u);
}

static inline bool cart_catalog_req_decode(const uint8_t *buf, size_t len, cart_catalog_req_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->offset = cart_rd_u32(&r);
    out->limit = cart_rd_u16(&r);
    cart_rd_zero(&r, 2u);
    return cart_rd_done(&r) && out->limit != 0u;
}

static inline void cart_catalog_head_encode(cart_wr_t *w, const cart_catalog_head_t *h)
{
    cart_wr_u32(w, h->next_offset);
    cart_wr_u16(w, h->count);
    cart_wr_u16(w, h->flags);
}

static inline bool cart_catalog_head_decode(cart_rd_t *r, cart_catalog_head_t *out)
{
    out->next_offset = cart_rd_u32(r);
    out->count = cart_rd_u16(r);
    out->flags = cart_rd_u16(r);
    if (((uint32_t)out->flags & ~(uint32_t)CART_CATALOG_PAGE_END) != 0u) r->bad = true;
    return !r->bad;
}

static inline void cart_catalog_item_encode(cart_wr_t *w, const cart_catalog_item_t *it)
{
    cart_wr_str(w, it->id, sizeof(it->id));
    cart_wr_str(w, it->name, sizeof(it->name));
    cart_wr_str(w, it->detail, sizeof(it->detail));
    cart_wr_u32(w, it->expected);
    cart_wr_u32(w, it->actual);
    cart_wr_u32(w, it->grant_bytes);
    cart_wr_i32(w, it->io_err);
    cart_wr_u16(w, it->reason);
    cart_wr_u8(w, it->optional_issues);
    cart_wr_u8(w, it->flags);
}

static inline bool cart_catalog_item_decode(cart_rd_t *r, cart_catalog_item_t *out)
{
    cart_rd_str(r, out->id, sizeof(out->id));
    cart_rd_str(r, out->name, sizeof(out->name));
    cart_rd_str(r, out->detail, sizeof(out->detail));
    out->expected = cart_rd_u32(r);
    out->actual = cart_rd_u32(r);
    out->grant_bytes = cart_rd_u32(r);
    out->io_err = cart_rd_i32(r);
    out->reason = cart_rd_u16(r);
    out->optional_issues = cart_rd_u8(r);
    out->flags = cart_rd_u8(r);
    if (!r->bad && (out->id[0] == '\0' || out->name[0] == '\0' ||
                    out->reason > CART_PF_HOST_MEMORY_EXCEEDED)) {
        r->bad = true;
    }
    if (((uint32_t)out->flags & ~(uint32_t)CART_CATALOG_ITEM_DEGRADED) != 0u) r->bad = true;
    return !r->bad;
}

#endif /* CARTOS_CATALOG_V1_H */
