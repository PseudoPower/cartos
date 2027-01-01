#include "mock_runner.h"
#include <string.h>

static cart_err_t mr_load(void *ctx, const uint8_t *image, size_t image_len)
{
    mock_runner_t *r = (mock_runner_t *)ctx;
    ++r->load_calls;
    if (r->fail_next_load != CART_OK) {
        const cart_err_t err = r->fail_next_load;
        r->fail_next_load = CART_OK;
        return err;
    }
    r->loaded_image = image;
    r->loaded_len = image_len;
    r->is_loaded = true;
    return CART_OK;
}

static cart_step_status_t mr_step(void *ctx,
                                  cart_host_t *host,
                                  const cart_guest_ops_t *ops,
                                  const cart_event_t *ev_or_null,
                                  uint32_t insn_budget,
                                  uint64_t deadline_us)
{
    mock_runner_t *r = (mock_runner_t *)ctx;
    ++r->step_calls;
    if (r->log_count < MOCK_RUNNER_MAX_LOG) {
        mock_step_record_t *rec = &r->log[r->log_count++];
        rec->is_resume = (ev_or_null == NULL);
        if (ev_or_null) {
            rec->ev = *ev_or_null;
        } else {
            rec->ev = (cart_event_t){0};
        }
        rec->insn_budget = insn_budget;
        rec->deadline_us = deadline_us;
    }
    if (r->step_fn) {
        return r->step_fn(r, r->user_ctx, host, ops, ev_or_null, insn_budget, deadline_us);
    }
    return CART_STEP_WAITING;
}

static void mr_unload(void *ctx)
{
    mock_runner_t *r = (mock_runner_t *)ctx;
    ++r->unload_calls;
    r->loaded_image = NULL;
    r->loaded_len = 0u;
    r->is_loaded = false;
}

void mock_runner_init(mock_runner_t *r, mock_step_fn step_fn, void *user_ctx)
{
    memset(r, 0, sizeof(*r));
    r->step_fn = step_fn;
    r->user_ctx = user_ctx;
}

void mock_runner_clear_log(mock_runner_t *r)
{
    r->log_count = 0u;
}

cart_runner_t mock_runner_interface(mock_runner_t *r)
{
    return (cart_runner_t){
        .ctx    = r,
        .load   = mr_load,
        .step   = mr_step,
        .unload = mr_unload
    };
}
