#ifndef CARTOS_LIBRARY_V1_H
#define CARTOS_LIBRARY_V1_H

/* library v1: which music there is, one directory at a time. Two synchronous
 * operations.
 *
 *   OPEN  directory[0..512], UTF-8, no NUL; empty = the top  -> count:u32 flags:u32   8 B
 *         reads the directory and keeps it until the next OPEN or the end of the
 *         application. Directories first, then files, each by name with numbers
 *         in order. Only MP3 and WAV files by their ending, nothing hidden.
 *   LIST  offset:u32 limit:u16 reserved:u16                                       8 B
 *         -> next_offset:u32 count:u16 flags:u16, then count items               8 B
 *         item: kind:u8 len:u8 name[len]
 *
 * Items come as OPEN found them, CART_ERR_NOT_FOUND before the first OPEN. An
 * offset past the end is an empty last page, limit 0 is CART_ERR_INVALID. A
 * buffer too small for even one item is CART_ERR_OVERFLOW. directory/name is
 * what OPEN and the audio service take. */
#include "cart_abi_wire.h"

#define CART_LIBRARY_SERVICE "library"
#define CART_LIBRARY_VERSION 1u

enum { CART_LIBRARY_OP_OPEN = 1, CART_LIBRARY_OP_LIST = 2 };

#define CART_LIBRARY_URI_MAX   512u
#define CART_LIBRARY_NAME_MAX  255u
#define CART_LIBRARY_INFO_SIZE 8u
#define CART_LIBRARY_REQ_SIZE  8u
#define CART_LIBRARY_HEAD_SIZE 8u
#define CART_LIBRARY_ITEM_MAX  (2u + CART_LIBRARY_NAME_MAX)

enum { CART_LIBRARY_TRUNCATED = 1u << 0 }; /* OPEN: there is more than fits */
enum { CART_LIBRARY_PAGE_END = 1u << 0 };  /* LIST */

typedef enum { CART_LIBRARY_DIR = 0, CART_LIBRARY_FILE = 1 } cart_library_kind_t;

typedef struct {
    uint32_t count;
    uint32_t flags;
} cart_library_info_t;

typedef struct {
    uint32_t next_offset;
    uint16_t count;
    uint16_t flags;
} cart_library_head_t;

typedef struct {
    cart_library_kind_t kind;
    const char         *name; /* len bytes inside the response, not terminated */
    uint8_t             len;
} cart_library_item_t;

static inline void cart_library_info_encode(cart_wr_t *w, const cart_library_info_t *i)
{
    cart_wr_u32(w, i->count);
    cart_wr_u32(w, i->flags);
}

static inline bool cart_library_info_decode(const uint8_t *buf, size_t len, cart_library_info_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->count = cart_rd_u32(&r);
    out->flags = cart_rd_u32(&r);
    return cart_rd_done(&r) && out->flags <= (uint32_t)CART_LIBRARY_TRUNCATED;
}

static inline void cart_library_req_encode(cart_wr_t *w, uint32_t offset, uint16_t limit)
{
    cart_wr_u32(w, offset);
    cart_wr_u16(w, limit);
    cart_wr_u16(w, 0u);
}

static inline bool cart_library_req_decode(const uint8_t *buf, size_t len, uint32_t *offset, uint16_t *limit)
{
    cart_rd_t r = cart_rd_init(buf, len);
    *offset = cart_rd_u32(&r);
    *limit = cart_rd_u16(&r);
    cart_rd_zero(&r, 2u);
    return cart_rd_done(&r) && *limit != 0u;
}

static inline void cart_library_head_encode(cart_wr_t *w, const cart_library_head_t *h)
{
    cart_wr_u32(w, h->next_offset);
    cart_wr_u16(w, h->count);
    cart_wr_u16(w, h->flags);
}

static inline bool cart_library_head_decode(cart_rd_t *r, cart_library_head_t *out)
{
    out->next_offset = cart_rd_u32(r);
    out->count = cart_rd_u16(r);
    out->flags = cart_rd_u16(r);
    if (out->flags > (uint32_t)CART_LIBRARY_PAGE_END) r->bad = true;
    return !r->bad;
}

static inline bool cart_library_item_decode(cart_rd_t *r, cart_library_item_t *out)
{
    const uint8_t kind = cart_rd_u8(r);
    out->kind = (cart_library_kind_t)kind;
    out->len = cart_rd_u8(r);
    const uint8_t *p = cart_rd_take(r, out->len);
    if (!p || kind > (uint8_t)CART_LIBRARY_FILE || out->len == 0u || !cart_utf8_valid(p, out->len)) {
        r->bad = true;
        return false;
    }
    out->name = (const char *)p;
    return true;
}

#endif /* CARTOS_LIBRARY_V1_H */
