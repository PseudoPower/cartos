#ifndef CARTOS_RULES_H
#define CARTOS_RULES_H

/* Private, allocation-free rules for the host main loop. */
#include "cart_types_internal.h"
#include <string.h>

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

static inline cart_pick_t cart_pick_regular(cart_pick_t last, bool fifo, bool ready)
{
    if (fifo && (!ready || last != CART_PICK_FIFO)) return CART_PICK_FIFO;
    return ready ? CART_PICK_READY : CART_PICK_NONE;
}

/* True when cap * slot_size is representable in size_max bytes. A zero slot
 * size cannot describe a table. Used before the first HAL allocation so a
 * 32-bit size_t cannot wrap the requested byte count. */
static inline bool cart_table_bytes_fit(uint32_t cap, size_t slot_size, size_t size_max)
{
    return slot_size != 0u && (size_t)cap <= size_max / slot_size;
}

/* Only the published architectures. Also bounds an index into cfg.runners. */
static inline bool cart_arch_supported(uint16_t arch)
{
    return arch == (uint16_t)CART_ARCH_NATIVE || arch == (uint16_t)CART_ARCH_RV32IM;
}

static inline bool cart_runner_installed(const cart_runner_t *r)
{
    return r->load && r->step && r->unload;
}

/* Lowest architecture this host runs, 0 when the table is unusable: empty,
 * a partly filled entry, or anything in the unnamed slot 0. */
static inline uint16_t cart_runners_first_arch(const cart_runner_t runners[CART_ARCH_SLOTS])
{
    uint16_t first = 0u;
    for (uint16_t a = 0u; a < CART_ARCH_SLOTS; ++a) {
        const cart_runner_t *r = &runners[a];
        if (!r->load && !r->step && !r->unload) continue;
        if (!cart_arch_supported(a) || !cart_runner_installed(r)) return 0u;
        if (first == 0u) first = a;
    }
    return first;
}

#endif
