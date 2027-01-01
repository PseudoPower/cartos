#ifndef CARTOS_RULES_H
#define CARTOS_RULES_H

/* Private, allocation-free rules for the host main loop. */
#include "cart_host.h"
#include <string.h>

typedef struct {
    uint32_t id; /* 0 means empty */
    const uint8_t *buf; /* borrowed only after body READY */
} cart_load_ref_t;

/* Move into an empty slot. A pending target never aliases the active load. */
static inline bool cart_move_load(cart_load_ref_t *dst, cart_load_ref_t *src)
{
    if (dst->id || !src->id) return false;
    *dst = *src;
    *src = (cart_load_ref_t){0};
    return true;
}

static inline void cart_drop_load(const cart_app_loader_t *loader, cart_load_ref_t *ref)
{
    if (!ref->id) return;
    const cart_load_ref_t old = *ref;
    *ref = (cart_load_ref_t){0};
    loader->release_load(loader->ctx, old.id, old.buf);
}

/* Absolute wall limit and cumulative step time for ONE event, across pumps.
 * For PAUSE use its own wall limit and set exec_limit_us to zero. */
typedef struct {
    uint64_t wall_deadline_us;
    uint64_t exec_limit_us;
    uint64_t exec_used_us;
} cart_event_clock_t;

static inline uint64_t cart_add_us(uint64_t start, uint64_t delta)
{
    return delta > UINT64_MAX - start ? UINT64_MAX : start + delta;
}

static inline uint64_t cart_deadline_us(uint64_t start, uint64_t limit)
{
    return limit ? cart_add_us(start, limit) : 0;
}

static inline uint64_t cart_earlier_deadline(uint64_t a, uint64_t b)
{
    return (a && (!b || a < b)) ? a : b;
}

/* Check before every step and after accumulating the elapsed step time,
 * before interpreting its return status. */
static inline bool cart_event_expired(const cart_event_clock_t *clock, uint64_t now)
{
    return (clock->wall_deadline_us && now >= clock->wall_deadline_us) ||
           (clock->exec_limit_us && clock->exec_used_us >= clock->exec_limit_us);
}

/* Call only after the expiry check. Zero disables just that one constraint. */
static inline uint64_t cart_step_deadline(const cart_event_clock_t *clock,
                                          uint64_t now, uint64_t pump_deadline)
{
    uint64_t limit = cart_earlier_deadline(pump_deadline, clock->wall_deadline_us);
    if (clock->exec_limit_us) {
        const uint64_t remaining = clock->exec_limit_us - clock->exec_used_us;
        limit = cart_earlier_deadline(limit, cart_add_us(now, remaining));
    }
    return limit;
}

/* Feed every issue to the optional visitor, but preserve only the first
 * blocker for the launch result. The caller initializes first to CART_PF_OK. */
static inline void cart_report_issue(cart_preflight_diag_t *first,
                                     cart_preflight_visit_fn visit, void *ctx,
                                     const cart_preflight_diag_t *issue, bool optional)
{
    if (!optional && first->reason == CART_PF_OK) *first = *issue;
    if (visit) visit(ctx, issue, optional);
}

/* Main thread only. target_app_gen == 0 means the slot is empty. The switch
 * admission check must reject new work while this event awaits dispatch. */
static inline cart_err_t cart_save_launch_failure(cart_event_t *slot, uint32_t gen,
                                                 const cart_preflight_diag_t *diag)
{
    if (slot->target_app_gen) return CART_ERR_BUSY;
    if (!gen || diag->reason == CART_PF_OK) return CART_ERR_INVALID;

    cart_launch_fail_payload_t payload = {.expected = diag->expected, .actual = diag->actual};
    memcpy(payload.app_id, diag->app_id, sizeof(payload.app_id));
    memcpy(payload.detail_name, diag->detail_name, sizeof(payload.detail_name));
    *slot = (cart_event_t){
        .type = CART_EV_LAUNCH_FAILED, .target_app_gen = gen,
        .arg0 = (uint32_t)diag->reason, .arg1 = (int32_t)diag->io_err,
        .payload_len = sizeof(payload)
    };
    memcpy(slot->payload, &payload, sizeof(payload));
    return CART_OK;
}

static inline bool cart_take_launch_failure(cart_event_t *slot, uint32_t gen,
                                            cart_event_t *out)
{
    const bool deliver = gen && gen == slot->target_app_gen;
    if (deliver) *out = *slot;
    *slot = (cart_event_t){0};
    return deliver;
}

/* Only for a regular dispatch opportunity. Update last on actual dispatch,
 * never on a continuation, idle pump or lifecycle event. */
typedef enum { CART_PICK_NONE, CART_PICK_FIFO, CART_PICK_READY } cart_pick_t;

static inline cart_pick_t cart_pick_regular(cart_pick_t last, bool fifo, bool ready)
{
    if (fifo && (!ready || last != CART_PICK_FIFO)) return CART_PICK_FIFO;
    return ready ? CART_PICK_READY : CART_PICK_NONE;
}

#endif
