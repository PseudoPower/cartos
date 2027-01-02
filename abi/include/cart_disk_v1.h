#ifndef CARTOS_DISK_V1_H
#define CARTOS_DISK_V1_H

/* disk v1: lends the memory card to a computer, which sees a USB drive. Only one
 * side can have the card: while it is lent the device has no files at all.
 *
 *   GET        sync, (empty)   -> state:u32
 *   LEND       async, (empty)  CART_ERR_NOT_FOUND at once without a card
 *   TAKE_BACK  sync, (empty)   carried out soon after, also when the computer has
 *              not let go of the card. The device may start anew to read it again.
 *              So it does when the application that lent it ends.
 *
 * CART_EV_SERVICE to the application in front when the state changes: arg0 = state. */
#include "cart_abi_wire.h"

#define CART_DISK_SERVICE "disk"
#define CART_DISK_VERSION 1u

enum { CART_DISK_OP_GET = 1, CART_DISK_OP_LEND = 2, CART_DISK_OP_TAKE_BACK = 3 };

typedef enum {
    CART_DISK_NO_CARD = 0,
    CART_DISK_OURS    = 1,
    CART_DISK_WAITING = 2, /* lent, and no computer has come for it yet */
    CART_DISK_LENT    = 3, /* a computer has it */
    CART_DISK_EJECTED = 4, /* the computer has let go of it */
    CART_DISK_FAILED  = 5  /* lent, and the card does not read or write any more */
} cart_disk_state_t;

#define CART_DISK_STATE_SIZE 4u

static inline bool cart_disk_state_decode(const uint8_t *buf, size_t len, cart_disk_state_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    const uint32_t v = cart_rd_u32(&r);
    *out = (cart_disk_state_t)v;
    return cart_rd_done(&r) && v <= (uint32_t)CART_DISK_FAILED;
}

static inline cart_event_t cart_disk_event_encode(cart_disk_state_t state, uint16_t svc_id)
{
    return (cart_event_t){
        .type = CART_EV_SERVICE, .source_svc_id = svc_id, .target_app_gen = CART_APP_GEN_SYSTEM,
        .coalesce_key = 1u, .arg0 = (uint32_t)state
    };
}

static inline bool cart_disk_event_decode(const cart_event_t *ev, uint16_t svc_id, cart_disk_state_t *out)
{
    *out = (cart_disk_state_t)ev->arg0;
    return ev->type == CART_EV_SERVICE && ev->source_svc_id == svc_id && ev->payload_len == 0u &&
           ev->arg0 <= (uint32_t)CART_DISK_FAILED;
}

#endif /* CARTOS_DISK_V1_H */
