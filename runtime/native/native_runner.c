#include "native_runner.h"

#include <string.h>

/* Compares addresses only; an unknown image is never read. */
static const cart_native_app_entry_t *trusted_entry(const cart_registry_t *reg,
                                                    const uint8_t *image)
{
    for (uint16_t i = 0u; reg && i < reg->count; ++i) {
        const cart_native_app_entry_t *entry = reg->apps[i].entry;
        if (entry && (const void *)entry == (const void *)image) return entry;
    }
    return NULL;
}

static cart_err_t native_load(void *ctx, const uint8_t *image, size_t image_len)
{
    cart_native_runner_t *r = (cart_native_runner_t *)ctx;
    if (r->entry) return CART_ERR_BUSY;
    if (!image || image_len != sizeof(cart_native_app_entry_t)) return CART_ERR_INVALID;

    const cart_native_app_entry_t *entry = trusted_entry(r->reg, image);
    if (!entry || !entry->on_event) return CART_ERR_INVALID;

    if (entry->state_bytes != 0u) {
        r->state = r->sys.alloc_fn(r->sys.ctx, entry->state_bytes);
        if (!r->state) return CART_ERR_NOMEM;
        memset(r->state, 0, entry->state_bytes);
    }
    r->entry = entry;
    return CART_OK;
}

static cart_step_status_t native_step(void *ctx, cart_host_t *host, const cart_guest_ops_t *ops,
                                      const cart_event_t *ev_or_null, uint32_t insn_budget,
                                      uint64_t deadline_us)
{
    (void)insn_budget; /* native C cannot be metered or preempted */
    (void)deadline_us;
    cart_native_runner_t *r = (cart_native_runner_t *)ctx;
    if (!r->entry) return CART_STEP_FAULT;

    const cart_guest_ctx_t prev = cart_guest_native_bind((cart_guest_ctx_t){host, ops});
    const cart_app_result_t res = r->entry->on_event(r->state, ev_or_null);
    (void)cart_guest_native_bind(prev);

    switch (res) {
    case CART_APP_WAIT: return CART_STEP_WAITING;
    case CART_APP_MORE: return CART_STEP_BUDGET_HIT;
    case CART_APP_EXIT: return CART_STEP_EXITED;
    case CART_APP_FAIL:
    default:            return CART_STEP_FAULT;
    }
}

static void native_unload(void *ctx)
{
    cart_native_runner_t *r = (cart_native_runner_t *)ctx;
    if (r->state) r->sys.free_fn(r->sys.ctx, r->state);
    r->state = NULL;
    r->entry = NULL;
}

void cart_native_runner_init(cart_native_runner_t *r, const cart_sys_hal_t *sys,
                             const cart_registry_t *reg)
{
    *r = (cart_native_runner_t){.sys = *sys, .reg = reg};
}

cart_runner_t cart_native_runner_interface(cart_native_runner_t *r)
{
    return (cart_runner_t){
        .ctx = r, .load = native_load, .step = native_step, .unload = native_unload
    };
}
