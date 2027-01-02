#ifndef CARTOS_SETTINGS_V1_H
#define CARTOS_SETTINGS_V1_H

/* settings v1: what a person chooses for the whole device. The host applies and
 * keeps it. A device without one of them answers CART_ERR_NOT_FOUND.
 *
 *   GET   id:u32           -> value:u32
 *   STEP  id:u32 way:i32   -> value:u32   way -1 or 1, to the next one there is
 *
 * CART_EV_SERVICE to the application in front after every change, also by keys
 * of the host: arg0 = id, arg1 = value. Only the latest per id is kept. */
#include "cart_abi_wire.h"

#define CART_SETTINGS_SERVICE "settings"
#define CART_SETTINGS_VERSION 1u

enum { CART_SETTINGS_OP_GET = 1, CART_SETTINGS_OP_STEP = 2 };

typedef enum {
    CART_SETTING_VOLUME = 1,     /* 0..100 */
    CART_SETTING_BRIGHTNESS = 2, /* per cent, never 0 */
    CART_SETTING_SCREEN_OFF = 3, /* seconds without a key, 0 = never */
    CART_SETTING_VISUAL = 4,     /* as in CART_UI_VISUAL, goes round */
    CART_SETTING_SLEEP = 5,      /* seconds without a key or music, 0 = never */
    CART_SETTING_LIGHT = 6,      /* in front of paper, per cent, 0 = off */
    CART_SETTING_WARMTH = 7,     /* of that light, 0 = cold, 100 = warm */
    CART_SETTING_HAPTIC = 8,     /* keys can be felt: 0 = not, 1 weakly .. 3 strongly */
    CART_SETTING_LAST = CART_SETTING_HAPTIC
} cart_setting_t;

#define CART_SETTINGS_GET_SIZE   4u
#define CART_SETTINGS_STEP_SIZE  8u
#define CART_SETTINGS_VALUE_SIZE 4u

static inline void cart_settings_step_encode(cart_wr_t *w, uint32_t id, int32_t way)
{
    cart_wr_u32(w, id);
    cart_wr_i32(w, way);
}

static inline bool cart_settings_step_decode(const uint8_t *buf, size_t len, uint32_t *id, int32_t *way)
{
    cart_rd_t r = cart_rd_init(buf, len);
    *id = cart_rd_u32(&r);
    *way = cart_rd_i32(&r);
    return cart_rd_done(&r) && (*way == 1 || *way == -1);
}

/* A GET request and every response. */
static inline bool cart_settings_u32_decode(const uint8_t *buf, size_t len, uint32_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    *out = cart_rd_u32(&r);
    return cart_rd_done(&r);
}

static inline cart_event_t cart_settings_event_encode(uint32_t id, uint32_t value, uint16_t svc_id)
{
    return (cart_event_t){
        .type = CART_EV_SERVICE, .source_svc_id = svc_id, .target_app_gen = CART_APP_GEN_SYSTEM,
        .coalesce_key = id, .arg0 = id, .arg1 = (int32_t)value
    };
}

static inline bool cart_settings_event_decode(const cart_event_t *ev, uint16_t svc_id, uint32_t *id, uint32_t *value)
{
    *id = ev->arg0;
    *value = (uint32_t)ev->arg1;
    return ev->type == CART_EV_SERVICE && ev->source_svc_id == svc_id && ev->payload_len == 0u && ev->arg0 != 0u;
}

#endif /* CARTOS_SETTINGS_V1_H */
