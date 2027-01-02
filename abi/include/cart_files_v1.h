#ifndef CARTOS_FILES_V1_H
#define CARTOS_FILES_V1_H

/* files v1: what is on the card, one directory at a time. Names only: opening a
 * file is up to the service that understands it, by the path directory/name.
 *
 *   OPEN  async, types_len:u8 types directory[0..512], UTF-8, no NUL
 *         -> payload count:u32 flags:u32 (8 B)
 *         reads the directory, "" for the top, and keeps it until the next OPEN
 *         or the end of the application. Directories first, then files, each by
 *         name with numbers in order, without what is hidden or what computers
 *         leave on a card. types are the endings the caller can use, in lower
 *         case with one space between: "mp3 wav". "" for every file, and for the
 *         directory CART_FILES_OWN at the top, left out otherwise. One that has
 *         not been read yet when the next comes ends with CART_ERR_STALE.
 *   LIST  sync, offset:u32 limit:u16 reserved:u16                                8 B
 *         -> next_offset:u32 count:u16 flags:u16, then count items               8 B
 *         item: kind:u8 len:u8 name[len]
 *   FIND  sync, name                                                 -> offset:u32 4 B
 *         where an item of that name stands, CART_ERR_NOT_FOUND if there is none.
 *
 * Items come as OPEN found them, CART_ERR_NOT_FOUND before the first OPEN. An
 * offset past the end is an empty last page, limit 0 is CART_ERR_INVALID. A
 * buffer too small for even one item is CART_ERR_OVERFLOW. */
#include "cart_abi_wire.h"

#define CART_FILES_SERVICE "files"
#define CART_FILES_VERSION 1u
#define CART_FILES_OWN     "cartos" /* what the system keeps for the user */

enum { CART_FILES_OP_OPEN = 1, CART_FILES_OP_LIST = 2, CART_FILES_OP_FIND = 3 };

#define CART_FILES_URI_MAX   512u
#define CART_FILES_NAME_MAX  255u
#define CART_FILES_TYPES_MAX 64u
#define CART_FILES_OPEN_MAX  (1u + CART_FILES_TYPES_MAX + CART_FILES_URI_MAX)
#define CART_FILES_INFO_SIZE 8u
#define CART_FILES_REQ_SIZE  8u
#define CART_FILES_HEAD_SIZE 8u
#define CART_FILES_ITEM_MAX  (2u + CART_FILES_NAME_MAX)

enum { CART_FILES_TRUNCATED = 1u << 0 }; /* OPEN: there is more than fits */
enum { CART_FILES_PAGE_END = 1u << 0 };  /* LIST */

typedef enum { CART_FILES_DIR = 0, CART_FILES_FILE = 1 } cart_files_kind_t;

typedef struct {
    uint32_t count;
    uint32_t flags;
} cart_files_info_t;

typedef struct {
    uint32_t next_offset;
    uint16_t count;
    uint16_t flags;
} cart_files_head_t;

typedef struct {
    cart_files_kind_t kind;
    const char         *name; /* len bytes inside the response, not terminated */
    uint8_t             len;
} cart_files_item_t;

static inline bool cart_files_types_ok(const uint8_t *types, size_t len)
{
    if (len > CART_FILES_TYPES_MAX) return false;
    for (size_t i = 0u; i < len; ++i) {
        const uint8_t c = types[i];
        if (c == ' ' ? i == 0u || i + 1u == len || types[i - 1u] == ' '
                     : c <= ' ' || c > '~' || c == '.' || c == '/' || (c >= 'A' && c <= 'Z')) {
            return false;
        }
    }
    return true;
}

static inline void cart_files_open_encode(cart_wr_t *w, const char *types, const char *dir, size_t dir_len)
{
    const size_t n = strlen(types);
    if (dir_len > CART_FILES_URI_MAX || !cart_files_types_ok((const uint8_t *)types, n)) {
        w->bad = true;
        return;
    }
    cart_wr_u8(w, (uint8_t)n);
    cart_wr_bytes(w, types, n);
    cart_wr_bytes(w, dir, dir_len);
}

/* Both point into buf and are not terminated. */
static inline bool cart_files_open_decode(const uint8_t *buf, size_t len, const char **types, size_t *types_len,
                                          const char **dir, size_t *dir_len)
{
    if (!buf || len == 0u || 1u + (size_t)buf[0] > len) return false;
    *types = (const char *)buf + 1;
    *types_len = buf[0];
    *dir = *types + *types_len;
    *dir_len = len - 1u - *types_len;
    return cart_files_types_ok(buf + 1, *types_len) && *dir_len <= CART_FILES_URI_MAX &&
           (*dir_len == 0u || cart_utf8_valid((const uint8_t *)*dir, *dir_len));
}

static inline void cart_files_info_encode(cart_wr_t *w, const cart_files_info_t *i)
{
    cart_wr_u32(w, i->count);
    cart_wr_u32(w, i->flags);
}

static inline bool cart_files_info_decode(const uint8_t *buf, size_t len, cart_files_info_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->count = cart_rd_u32(&r);
    out->flags = cart_rd_u32(&r);
    return cart_rd_done(&r) && out->flags <= (uint32_t)CART_FILES_TRUNCATED;
}

static inline void cart_files_req_encode(cart_wr_t *w, uint32_t offset, uint16_t limit)
{
    cart_wr_u32(w, offset);
    cart_wr_u16(w, limit);
    cart_wr_u16(w, 0u);
}

static inline bool cart_files_req_decode(const uint8_t *buf, size_t len, uint32_t *offset, uint16_t *limit)
{
    cart_rd_t r = cart_rd_init(buf, len);
    *offset = cart_rd_u32(&r);
    *limit = cart_rd_u16(&r);
    cart_rd_zero(&r, 2u);
    return cart_rd_done(&r) && *limit != 0u;
}

static inline void cart_files_head_encode(cart_wr_t *w, const cart_files_head_t *h)
{
    cart_wr_u32(w, h->next_offset);
    cart_wr_u16(w, h->count);
    cart_wr_u16(w, h->flags);
}

static inline bool cart_files_head_decode(cart_rd_t *r, cart_files_head_t *out)
{
    out->next_offset = cart_rd_u32(r);
    out->count = cart_rd_u16(r);
    out->flags = cart_rd_u16(r);
    if (out->flags > (uint32_t)CART_FILES_PAGE_END) r->bad = true;
    return !r->bad;
}

static inline bool cart_files_item_decode(cart_rd_t *r, cart_files_item_t *out)
{
    const uint8_t kind = cart_rd_u8(r);
    out->kind = (cart_files_kind_t)kind;
    out->len = cart_rd_u8(r);
    const uint8_t *p = cart_rd_take(r, out->len);
    if (!p || kind > (uint8_t)CART_FILES_FILE || out->len == 0u || !cart_utf8_valid(p, out->len)) {
        r->bad = true;
        return false;
    }
    out->name = (const char *)p;
    return true;
}

#endif /* CARTOS_FILES_V1_H */
