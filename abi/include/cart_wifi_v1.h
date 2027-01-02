#ifndef CARTOS_WIFI_V1_H
#define CARTOS_WIFI_V1_H

/* wifi v1: which networks the device uses. For the settings alone; whoever needs a
 * connection gets one from the host, which makes it when it is needed and drops it
 * some time after.
 *
 *   GET     sync, (empty)  -> state:u8 strength:u8 reserved:u8 name_len:u8 name
 *   LIST    sync, index:u32 -> flags:u8 strength:u8 reserved:u8 name_len:u8 name
 *           What SCAN found last, strongest first, then those which are only kept.
 *           CART_ERR_NOT_FOUND behind the last one.
 *   SWITCH  async, on:u32. Kept.
 *   SCAN    async, (empty)
 *   JOIN    async, name_len:u8 key_len:u8 name key
 *           The network is kept once that has worked. Without a key an open one, or
 *           the key that is kept. CART_ERR_DENIED the key is wrong, CART_ERR_NOT_FOUND
 *           no such network here, CART_ERR_IO it does not answer.
 *   FORGET  async, name_len:u8 name
 *
 * One of the asynchronous ones at a time, otherwise CART_ERR_BUSY. Switched off, SCAN
 * and JOIN are CART_ERR_STALE. A name is UTF-8 without control characters, 1 to 32
 * bytes; networks with others are left out. strength is 0 to 4.
 *
 * CART_EV_SERVICE to the application in front when what GET tells has changed. */
#include "cart_abi_wire.h"

#define CART_WIFI_SERVICE "wifi"
#define CART_WIFI_VERSION 1u

enum {
    CART_WIFI_OP_GET = 1, CART_WIFI_OP_LIST = 2, CART_WIFI_OP_SWITCH = 3, CART_WIFI_OP_SCAN = 4,
    CART_WIFI_OP_JOIN = 5, CART_WIFI_OP_FORGET = 6
};

typedef enum {
    CART_WIFI_OFF        = 0,
    CART_WIFI_RESTING    = 1, /* on, and nobody needs it */
    CART_WIFI_CONNECTING = 2,
    CART_WIFI_CONNECTED  = 3  /* to name, with this strength */
} cart_wifi_status_t;

enum {
    CART_WIFI_LOCKED = 1u << 0, /* wants a key */
    CART_WIFI_KEPT   = 1u << 1
};

#define CART_WIFI_STRENGTH_MAX 4u
#define CART_WIFI_NAME_MAX     32u
#define CART_WIFI_KEY_MAX      64u
#define CART_WIFI_INFO_MAX     (4u + CART_WIFI_NAME_MAX)
#define CART_WIFI_JOIN_MAX     (2u + CART_WIFI_NAME_MAX + CART_WIFI_KEY_MAX)

/* The answer to GET, where what is a cart_wifi_status_t, and to LIST, where it is flags. */
typedef struct {
    uint8_t what, strength;
    char    name[CART_WIFI_NAME_MAX + 1u];
} cart_wifi_info_t;

static inline bool cart_wifi_name_ok(const char *name, size_t len)
{
    if (len == 0u || len > CART_WIFI_NAME_MAX || !cart_utf8_valid((const uint8_t *)name, len)) return false;
    for (size_t i = 0u; i < len; ++i) {
        if ((uint8_t)name[i] < 0x20u || name[i] == 0x7F) return false;
    }
    return true;
}

static inline void cart_wifi_info_encode(cart_wr_t *w, const cart_wifi_info_t *s)
{
    const size_t n = strlen(s->name);
    cart_wr_u8(w, s->what);
    cart_wr_u8(w, s->strength);
    cart_wr_u8(w, 0u);
    cart_wr_u8(w, (uint8_t)n);
    cart_wr_bytes(w, s->name, n);
}

static inline bool cart_wifi_info_decode(const uint8_t *buf, size_t len, cart_wifi_info_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    memset(out, 0, sizeof(*out));
    out->what = cart_rd_u8(&r);
    out->strength = cart_rd_u8(&r);
    cart_rd_zero(&r, 1u);
    const size_t n = cart_rd_u8(&r);
    if (n > CART_WIFI_NAME_MAX) return false;
    cart_rd_bytes(&r, out->name, n);
    return cart_rd_done(&r) && out->strength <= CART_WIFI_STRENGTH_MAX && (n == 0u || cart_wifi_name_ok(out->name, n));
}

static inline void cart_wifi_join_encode(cart_wr_t *w, const char *name, const char *key)
{
    const size_t n = strlen(name), k = strlen(key);
    if (!cart_wifi_name_ok(name, n) || k > CART_WIFI_KEY_MAX) {
        w->bad = true;
        return;
    }
    cart_wr_u8(w, (uint8_t)n);
    cart_wr_u8(w, (uint8_t)k);
    cart_wr_bytes(w, name, n);
    cart_wr_bytes(w, key, k);
}

static inline bool cart_wifi_join_decode(const uint8_t *buf, size_t len, char name[CART_WIFI_NAME_MAX + 1u],
                                         char key[CART_WIFI_KEY_MAX + 1u])
{
    cart_rd_t r = cart_rd_init(buf, len);
    const size_t n = cart_rd_u8(&r), k = cart_rd_u8(&r);
    if (n > CART_WIFI_NAME_MAX || k > CART_WIFI_KEY_MAX) return false;
    memset(name, 0, CART_WIFI_NAME_MAX + 1u);
    memset(key, 0, CART_WIFI_KEY_MAX + 1u);
    cart_rd_bytes(&r, name, n);
    cart_rd_bytes(&r, key, k);
    return cart_rd_done(&r) && cart_wifi_name_ok(name, n) && strlen(key) == k;
}

static inline void cart_wifi_forget_encode(cart_wr_t *w, const char *name)
{
    const size_t n = strlen(name);
    if (!cart_wifi_name_ok(name, n)) {
        w->bad = true;
        return;
    }
    cart_wr_u8(w, (uint8_t)n);
    cart_wr_bytes(w, name, n);
}

static inline bool cart_wifi_forget_decode(const uint8_t *buf, size_t len, char name[CART_WIFI_NAME_MAX + 1u])
{
    cart_rd_t r = cart_rd_init(buf, len);
    const size_t n = cart_rd_u8(&r);
    if (n > CART_WIFI_NAME_MAX) return false;
    memset(name, 0, CART_WIFI_NAME_MAX + 1u);
    cart_rd_bytes(&r, name, n);
    return cart_rd_done(&r) && cart_wifi_name_ok(name, n);
}

static inline cart_event_t cart_wifi_event_encode(uint16_t svc_id)
{
    return (cart_event_t){
        .type = CART_EV_SERVICE, .source_svc_id = svc_id, .target_app_gen = CART_APP_GEN_SYSTEM, .coalesce_key = 1u
    };
}

static inline bool cart_wifi_event_decode(const cart_event_t *ev, uint16_t svc_id)
{
    return ev->type == CART_EV_SERVICE && ev->source_svc_id == svc_id && ev->payload_len == 0u;
}

#endif /* CARTOS_WIFI_V1_H */
