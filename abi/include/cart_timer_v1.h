#ifndef CARTOS_TIMER_V1_H
#define CARTOS_TIMER_V1_H

#include "cart_abi_wire.h"

#define CART_TIMER_SERVICE "timer"
#define CART_TIMER_VERSION 1u
#define CART_TIMER_MAX_SLOTS 8u
#define CART_TIMER_MAX_MS 86400000u
#define CART_TIMER_FLAG_REPEAT 1u
#define CART_TIMER_SET_SIZE 12u
#define CART_TIMER_CANCEL_SIZE 4u
#define CART_TIMER_NOW_SIZE 8u

/* SET replaces the same ID. CANCEL 0 stops all future firings. Neither
 * retracts events already in the queue. NOW_MS reads a monotonic clock. */
enum { CART_TIMER_OP_SET = 1, CART_TIMER_OP_CANCEL = 2, CART_TIMER_OP_NOW_MS = 3 };

typedef struct {
    uint32_t id, period_ms, flags;
} cart_timer_set_t;

static inline void cart_timer_set_encode(cart_wr_t *w, const cart_timer_set_t *s)
{
    cart_wr_u32(w, s->id);
    cart_wr_u32(w, s->period_ms);
    cart_wr_u32(w, s->flags);
}

static inline bool cart_timer_set_decode(const uint8_t *buf, size_t len, cart_timer_set_t *s)
{
    cart_rd_t r = cart_rd_init(buf, len);
    s->id = cart_rd_u32(&r);
    s->period_ms = cart_rd_u32(&r);
    s->flags = cart_rd_u32(&r);
    return cart_rd_done(&r) && s->id && s->period_ms && s->period_ms <= CART_TIMER_MAX_MS &&
           (s->flags & ~CART_TIMER_FLAG_REPEAT) == 0u;
}

static inline void cart_timer_cancel_encode(cart_wr_t *w, uint32_t id) { cart_wr_u32(w, id); }

static inline bool cart_timer_cancel_decode(const uint8_t *buf, size_t len, uint32_t *id)
{
    cart_rd_t r = cart_rd_init(buf, len);
    *id = cart_rd_u32(&r);
    return cart_rd_done(&r);
}

static inline void cart_timer_now_encode(cart_wr_t *w, uint64_t ms)
{
    cart_wr_u32(w, (uint32_t)ms);
    cart_wr_u32(w, (uint32_t)(ms >> 32));
}

static inline bool cart_timer_now_decode(const uint8_t *buf, size_t len, uint64_t *ms)
{
    cart_rd_t r = cart_rd_init(buf, len);
    *ms = cart_rd_u32(&r);
    *ms |= (uint64_t)cart_rd_u32(&r) << 32;
    return cart_rd_done(&r);
}

/* count is cumulative since SET, including missed periods, saturating at
 * INT32_MAX. The newest event replaces older queued events for this ID. */
static inline bool cart_timer_event_decode(const cart_event_t *ev, uint16_t svc,
                                           uint32_t *id, uint32_t *count)
{
    if (!ev || ev->type != CART_EV_TIMER || ev->source_svc_id != svc || !ev->arg0 ||
        ev->coalesce_key != ev->arg0 || ev->arg1 <= 0 || ev->payload_len != 0u) return false;
    *id = ev->arg0;
    *count = (uint32_t)ev->arg1;
    return true;
}

#endif
