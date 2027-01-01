#ifndef CARTOS_MOCK_RUNNER_H
#define CARTOS_MOCK_RUNNER_H

#include "cart_host.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mock_runner mock_runner_t;

/* Custom per-step callback executed by mock_runner when handling an event/slice.
 * Receives the loaded image bytes, host, guest_ops, ev_or_null, insn_budget,
 * and absolute deadline_us so tests can drive arbitrary guest behavior. */
typedef cart_step_status_t (*mock_step_fn)(mock_runner_t *runner,
                                           void *user_ctx,
                                           cart_host_t *host,
                                           const cart_guest_ops_t *ops,
                                           const cart_event_t *ev_or_null,
                                           uint32_t insn_budget,
                                           uint64_t deadline_us);

#define MOCK_RUNNER_MAX_LOG 256u

typedef struct {
    bool         is_resume;
    cart_event_t ev;
    uint32_t     insn_budget;
    uint64_t     deadline_us;
} mock_step_record_t;

struct mock_runner {
    /* Optional custom hook; if NULL, returns CART_STEP_WAITING immediately. */
    mock_step_fn step_fn;
    void        *user_ctx;

    /* Optional load failure injection (one-shot if fail_next_load != CART_OK). */
    cart_err_t   fail_next_load;

    /* Observed image & lifecycle counters */
    const uint8_t *loaded_image;
    size_t         loaded_len;
    bool           is_loaded;
    uint32_t       load_calls;
    uint32_t       unload_calls;
    uint32_t       step_calls;

    /* Ring/linear log of received events (up to MOCK_RUNNER_MAX_LOG) */
    mock_step_record_t log[MOCK_RUNNER_MAX_LOG];
    uint32_t           log_count;
};

void          mock_runner_init(mock_runner_t *r, mock_step_fn step_fn, void *user_ctx);
void          mock_runner_clear_log(mock_runner_t *r);
cart_runner_t mock_runner_interface(mock_runner_t *r);

#ifdef __cplusplus
}
#endif

#endif /* CARTOS_MOCK_RUNNER_H */
