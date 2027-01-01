#ifndef CARTOS_POWER_V1_H
#define CARTOS_POWER_V1_H

/* power v1: how the device is supplied. The system decides when the screen goes
 * dark and when the device sleeps, and shows the battery itself. An application
 * can read, and ask that the device does not fall asleep while it works.
 *
 *   GET    (empty) -> percent:u32 flags:u32
 *   AWAKE  on:u32     0 or 1. Ends with the application. The screen may go dark all
 *                     the same, and an empty battery counts for more.
 *
 * CART_EV_SERVICE to the application in front when one of them changes:
 * arg0 = percent, arg1 = flags. */
#include "cart_abi_wire.h"

#define CART_POWER_SERVICE "power"
#define CART_POWER_VERSION 1u

enum { CART_POWER_OP_GET = 1, CART_POWER_OP_AWAKE = 2 };

#define CART_POWER_NO_BATTERY UINT32_MAX /* for percent: there is none, or nothing tells */

enum {
    CART_POWER_EXTERNAL = 1u << 0, /* supplied from outside, as far as the device can tell */
    CART_POWER_TELLS    = 1u << 1, /* the device knows about the next two */
    CART_POWER_CHARGING = 1u << 2,
    CART_POWER_FULL     = 1u << 3
};

typedef struct {
    uint32_t percent;
    uint32_t flags;
} cart_power_state_t;

#define CART_POWER_STATE_SIZE 8u
#define CART_POWER_AWAKE_SIZE 4u

static inline bool cart_power_state_decode(const uint8_t *buf, size_t len, cart_power_state_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->percent = cart_rd_u32(&r);
    out->flags = cart_rd_u32(&r);
    return cart_rd_done(&r) && (out->percent <= 100u || out->percent == CART_POWER_NO_BATTERY);
}

static inline cart_event_t cart_power_event_encode(const cart_power_state_t *s, uint16_t svc_id)
{
    return (cart_event_t){
        .type = CART_EV_SERVICE, .source_svc_id = svc_id, .target_app_gen = CART_APP_GEN_SYSTEM,
        .coalesce_key = 1u, .arg0 = s->percent, .arg1 = (int32_t)s->flags
    };
}

static inline bool cart_power_event_decode(const cart_event_t *ev, uint16_t svc_id, cart_power_state_t *out)
{
    *out = (cart_power_state_t){ev->arg0, (uint32_t)ev->arg1};
    return ev->type == CART_EV_SERVICE && ev->source_svc_id == svc_id && ev->payload_len == 0u &&
           (ev->arg0 <= 100u || ev->arg0 == CART_POWER_NO_BATTERY);
}

#endif /* CARTOS_POWER_V1_H */
