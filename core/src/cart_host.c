#include "cart_internal.h"

static bool copy_id_checked(char dst[CART_APP_ID_MAX], const char *src)
{
    if (!src) return false;
    const char *end = memchr(src, 0, CART_APP_ID_MAX);
    if (!end || end == src) return false;
    const size_t len = (size_t)(end - src);
    memset(dst, 0, CART_APP_ID_MAX);
    memcpy(dst, src, len);
    return true;
}

static bool validate_id_len(const char *src, cart_err_t *out_err)
{
    if (!src || src[0] == '\0') {
        *out_err = CART_ERR_INVALID;
        return false;
    }
    if (!memchr(src, 0, CART_APP_ID_MAX)) {
        *out_err = CART_ERR_OVERFLOW;
        return false;
    }
    return true;
}

static uint32_t alloc_load_id(cart_host_t *host)
{
    uint32_t id = host->next_load_id + 1u;
    if (!id) id = 1u;
    host->next_load_id = id;
    return id;
}

static void drop_target(cart_host_t *host, cart_target_t *t)
{
    cart_drop_load(&host->cfg.loader, &t->load);
    *t = (cart_target_t){0};
}

static void move_target(cart_target_t *dst, cart_target_t *src)
{
    cart_load_ref_t saved = src->load;
    cart_load_ref_t dst_load = dst->load;
    (void)cart_move_load(&dst_load, &saved);
    *dst = *src;
    dst->load = dst_load;
    *src = (cart_target_t){0};
}

/* =========================================================================
 * Guest Ops Implementations (passed to runner.step)
 * ========================================================================= */
static cart_err_t guest_svc_bind(cart_host_t *host,
                                 const char *name,
                                 uint16_t major_ver,
                                 uint16_t *out_id)
{
    return cart_bind_service(host, name, major_ver, out_id);
}

static cart_err_t guest_svc_call(cart_host_t *host,
                                 uint16_t svc_id,
                                 uint16_t op,
                                 const uint8_t *req,
                                 size_t req_len,
                                 uint8_t *resp,
                                 size_t *resp_io_len)
{
    if (!host || !svc_id || svc_id > CART_SERVICE_CAP) return CART_ERR_INVALID;
    const cart_service_t *svc = host->services[svc_id - 1u];
    if (!svc || !svc->call_sync) return CART_ERR_NOT_FOUND;
    if (!host->live_app_gen) return CART_ERR_STALE;

    if (host->cfg.authorize_svc &&
        !host->cfg.authorize_svc(host->cfg.authorize_ctx, host->active.app_id,
                                 svc->name, svc->version)) {
        return CART_ERR_DENIED;
    }
    const cart_mem_account_t account = {
        .app_gen = host->live_app_gen,
        .svc_id  = svc_id,
        .pool    = CART_MEM_APP
    };
    return svc->call_sync(svc->ctx, host, account, op, req, req_len, resp, resp_io_len);
}

static cart_err_t guest_svc_start(cart_host_t *host,
                                  uint16_t svc_id,
                                  uint16_t op,
                                  const uint8_t *req,
                                  size_t req_len,
                                  uint32_t *out_req_id)
{
    if (!host || !out_req_id || !svc_id || svc_id > CART_SERVICE_CAP) {
        return CART_ERR_INVALID;
    }
    const cart_service_t *svc = host->services[svc_id - 1u];
    if (!svc || !svc->call_async) return CART_ERR_NOT_FOUND;
    if (!host->live_app_gen) return CART_ERR_STALE;

    if (host->cfg.authorize_svc &&
        !host->cfg.authorize_svc(host->cfg.authorize_ctx, host->active.app_id,
                                 svc->name, svc->version)) {
        return CART_ERR_DENIED;
    }

    uint32_t slot_idx = 0u, app_gen = 0u, req_id = 0u;
    const cart_err_t rerr = cart_async_reserve_slot(host, svc_id, &slot_idx, &app_gen, &req_id);
    if (rerr != CART_OK) return rerr;

    const cart_mem_account_t account = {
        .app_gen = app_gen,
        .svc_id  = svc_id,
        .pool    = CART_MEM_APP
    };
    const cart_err_t cerr = svc->call_async(svc->ctx, host, account, req_id, op, req, req_len);
    if (cerr != CART_OK) {
        cart_async_rollback_slot(host, slot_idx, app_gen, req_id);
        return cerr;
    }
    *out_req_id = req_id;
    return CART_OK;
}

static cart_err_t guest_handle_drop(cart_host_t *host, cart_handle_t h)
{
    return cart_handle_release_app(host, h);
}

static cart_err_t guest_blob_read(cart_host_t *host,
                                  cart_handle_t blob,
                                  uint32_t offset,
                                  uint8_t *dst,
                                  size_t *io_len,
                                  uint32_t *out_total_len)
{
    if (!host || !io_len) return CART_ERR_INVALID;
    if (*io_len > 0u && !dst) return CART_ERR_INVALID;

    const cart_blob_desc_t *desc =
        (const cart_blob_desc_t *)cart_handle_get(host, blob, CART_TYPE_BLOB);
    if (!desc) return CART_ERR_NOT_FOUND;
    if (desc->len > 0u && !desc->data) return CART_ERR_INVALID;
    if (out_total_len) *out_total_len = desc->len;

    if (offset >= desc->len) {
        *io_len = 0u;
        return CART_OK;
    }
    const size_t avail = (size_t)(desc->len - offset);
    const size_t n = (*io_len < avail) ? *io_len : avail;
    if (n > 0u) memcpy(dst, desc->data + offset, n);
    *io_len = n;
    return CART_OK;
}

static cart_err_t request_switch_internal(cart_host_t *host,
                                          const char *app_id,
                                          const uint8_t *args,
                                          size_t args_len,
                                          bool from_guest,
                                          bool is_fallback,
                                          bool *inspect_rejected);

static cart_err_t guest_launch_app(cart_host_t *host,
                                   const char *app_id,
                                   const uint8_t *args,
                                   size_t args_len)
{
    return request_switch_internal(host, app_id, args, args_len, true, false, NULL);
}

static void guest_log_msg(cart_host_t *host, int level, const char *msg, size_t len)
{
    if (!host || !host->cfg.log_fn || (!msg && len != 0u)) return;
    if (len > CART_LOG_MSG_MAX) {
        len = CART_LOG_MSG_MAX;
        while (len > 0u && ((uint8_t)msg[len] & 0xC0u) == 0x80u) --len;
    }
    host->cfg.log_fn(host->cfg.log_ctx, host->active.app_id, level, msg, len);
}

/* =========================================================================
 * Lifecycle Helpers
 * ========================================================================= */
static void start_recovery_or_stop(cart_host_t *host,
                                   bool target_home,
                                   bool failed_was_fallback,
                                   cart_stop_reason_t single_stop)
{
    if (host->shutting_down) {
        host->stop_reason = CART_STOP_SHUTDOWN;
        host->state = CART_STATE_STOPPED;
        return;
    }
    if (host->cfg.mode == CART_HOST_MODE_SINGLE_APP) {
        host->stop_reason = single_stop;
        host->state = CART_STATE_STOPPED;
        return;
    }
    if (failed_was_fallback) {
        host->stop_reason = CART_STOP_FALLBACK_FAILED;
        host->state = CART_STATE_STOPPED;
        return;
    }

    const char *next_id = target_home ? host->home_id : host->fallback_id;
    bool is_fb = !target_home;
    if (target_home && strcmp(host->home_id, host->fallback_id) == 0) {
        is_fb = true;
    }

    cart_err_t err = request_switch_internal(host, next_id, NULL, 0u, false, is_fb, NULL);
    if (err != CART_OK) {
        if (!is_fb) {
            err = request_switch_internal(host, host->fallback_id, NULL, 0u, false, true, NULL);
        }
        if (err != CART_OK) {
            host->stop_reason = CART_STOP_FALLBACK_FAILED;
            host->state = CART_STATE_STOPPED;
            return;
        }
    }
    host->state = CART_STATE_IDLE;
}

/* Only for targets that passed preflight, which proved the slot is installed. */
static const cart_runner_t *target_runner(const cart_host_t *host, const cart_target_t *t)
{
    return &host->cfg.runners[t->arch];
}

static void unload_active(cart_host_t *host, bool keep_pending, bool is_shutdown)
{
    uint32_t old_gen = 0u;
    cart_lock(host);
    old_gen = host->live_app_gen;
    host->live_app_gen = 0u;
    if (is_shutdown) host->shutting_down = true;
    cart_mem_retire_locked(&host->ledger, is_shutdown);
    cart_unlock(host);

    if (old_gen != 0u) {
        for (uint16_t i = 0; i < CART_SERVICE_CAP; ++i) {
            const cart_service_t *svc = host->services[i];
            if (svc && svc->on_app_unload) {
                svc->on_app_unload(svc->ctx, host, old_gen);
            }
        }
    }

    drop_target(host, &host->cand);
    if (!keep_pending) drop_target(host, &host->pending);
    if (is_shutdown) drop_target(host, &host->loading);

    host->launch_fail_slot = (cart_event_t){0};
    host->cur_event = (cart_event_t){0};
    host->event_clock = (cart_event_clock_t){0};
    host->pause_insns_left = 0u;
    host->active_grant_bytes = 0u;
    host->last_pick = CART_PICK_NONE;

    cart_async_reap_all(host);
    cart_handle_reap_scope(host, CART_SCOPE_APP);

    if (host->active_loaded) {
        const cart_runner_t *runner = target_runner(host, &host->active);
        runner->unload(runner->ctx);
        host->active_loaded = false;
    }
    drop_target(host, &host->active);

    cart_lock(host);
    cart_event_filter_non_system_locked(host);
    cart_unlock(host);
}

static void begin_loading_pending(cart_host_t *host)
{
    if (!host->pending.load.id) {
        host->state = CART_STATE_IDLE;
        return;
    }
    move_target(&host->loading, &host->pending);
    host->load_polled = false;
    const cart_err_t err =
        host->cfg.loader.begin_load_body(host->cfg.loader.ctx, host->loading.load.id);
    if (err != CART_OK) {
        const bool was_fb = host->loading.is_fallback;
        drop_target(host, &host->loading);
        start_recovery_or_stop(host, false, was_fb, CART_STOP_LOAD_FAILED);
        return;
    }
    host->state = CART_STATE_LOADING;
}

static void enter_pause_or_load(cart_host_t *host)
{
    if (!host->active_loaded) {
        begin_loading_pending(host);
        return;
    }
    if (host->cfg.pause_budget_insns == 0u) {
        unload_active(host, true, false);
        begin_loading_pending(host);
        return;
    }
    host->pause_insns_left = host->cfg.pause_budget_insns;
    host->event_clock = (cart_event_clock_t){0}; /* step_pause starts it at the first step */
    host->state = CART_STATE_PAUSING;
}

static void handle_preflight_failure(cart_host_t *host,
                                     const cart_target_t *failed,
                                     const cart_preflight_diag_t *diag)
{
    host->last_preflight_diag = *diag;
    if (failed->from_guest && host->live_app_gen != 0u &&
        host->live_app_gen == failed->requester_gen) {
        (void)cart_save_launch_failure(&host->launch_fail_slot, failed->requester_gen, diag);
        return;
    }
    if (!host->active_loaded && host->state == CART_STATE_IDLE) {
        start_recovery_or_stop(host, false, failed->is_fallback, CART_STOP_PREFLIGHT_FAILED);
    }
}

static bool poll_candidate_preflight(cart_host_t *host)
{
    if (!host->cand.load.id) return false;

    memset(&host->inspect_manifest, 0, sizeof(host->inspect_manifest));
    bool is_xip = false;
    cart_err_t io_err = CART_OK;
    const cart_load_status_t st = host->cfg.loader.poll_inspect(
        host->cfg.loader.ctx, host->cand.load.id, &host->inspect_manifest, &is_xip, &io_err);
    if (st == CART_LOAD_PENDING) {
        host->cand_polled = true;
        return false;
    }
    host->cand_polled = false;

    if (st == CART_LOAD_ERROR) {
        cart_preflight_diag_t diag = {.reason = CART_PF_LOAD_ERROR};
        memcpy(diag.app_id, host->cand.app_id, sizeof(diag.app_id));
        diag.io_err = (io_err != CART_OK) ? io_err : CART_ERR_IO;
        const bool from_guest = host->cand.from_guest;
        const bool is_fallback = host->cand.is_fallback;
        const uint32_t req_gen = host->cand.requester_gen;
        drop_target(host, &host->cand);
        const cart_target_t meta = {
            .from_guest = from_guest, .is_fallback = is_fallback, .requester_gen = req_gen
        };
        handle_preflight_failure(host, &meta, &diag);
        return true;
    }

    cart_preflight_diag_t diag;
    uint32_t grant = 0u;
    const cart_err_t cerr = cart_host_check_manifest(
        host, host->cand.app_id, &host->inspect_manifest, is_xip, &diag, NULL, NULL, &grant);
    host->last_preflight_diag = diag;
    if (cerr != CART_OK) {
        const bool from_guest = host->cand.from_guest;
        const bool is_fallback = host->cand.is_fallback;
        const uint32_t req_gen = host->cand.requester_gen;
        drop_target(host, &host->cand);
        const cart_target_t meta = {
            .from_guest = from_guest, .is_fallback = is_fallback, .requester_gen = req_gen
        };
        handle_preflight_failure(host, &meta, &diag);
        return true;
    }

    host->cand.resources = host->inspect_manifest.resources;
    host->cand.arch = host->inspect_manifest.arch;
    move_target(&host->pending, &host->cand);
    return true;
}

static void init_event_clock(cart_host_t *host, uint64_t now)
{
    host->event_clock = (cart_event_clock_t){
        .wall_deadline_us = cart_deadline_us(
            now, (uint64_t)host->cfg.event_wall_timeout_ms * 1000u),
        .exec_limit_us = (uint64_t)host->cfg.event_exec_timeout_ms * 1000u,
        .exec_used_us  = 0u
    };
}

static bool step_pause(cart_host_t *host, uint32_t insn_budget, uint64_t pump_deadline)
{
    const uint64_t before = cart_now_us(host);
    if (cart_event_expired(&host->event_clock, before) || host->pause_insns_left == 0u) {
        unload_active(host, true, false);
        begin_loading_pending(host);
        return true;
    }
    if (pump_deadline && before >= pump_deadline) return false;

    const bool first = (host->state == CART_STATE_PAUSING);
    if (first) {
        host->event_clock.wall_deadline_us = cart_deadline_us(
            before, (uint64_t)host->cfg.pause_wall_timeout_ms * 1000u);
    }
    const uint64_t step_dl = cart_step_deadline(&host->event_clock, before, pump_deadline);
    const uint32_t grant = (insn_budget < host->pause_insns_left)
                               ? insn_budget
                               : host->pause_insns_left;

    const cart_event_t *ev_ptr = NULL;
    if (first) {
        host->cur_event = (cart_event_t){
            .type           = CART_EV_APP_PAUSE,
            .target_app_gen = host->live_app_gen
        };
        ev_ptr = &host->cur_event;
    }

    const cart_runner_t *runner = target_runner(host, &host->active);
    const cart_step_status_t st = runner->step(
        runner->ctx, host, &host->guest_ops, ev_ptr, grant, step_dl);
    const uint64_t after = cart_now_us(host);

    if (st == CART_STEP_BUDGET_HIT) {
        host->pause_insns_left -= grant;
        if (host->pause_insns_left == 0u || cart_event_expired(&host->event_clock, after)) {
            unload_active(host, true, false);
            begin_loading_pending(host);
        } else {
            host->state = CART_STATE_PAUSING_SLICE;
        }
    } else {
        unload_active(host, true, false);
        begin_loading_pending(host);
    }
    return true;
}

static bool step_loading(cart_host_t *host)
{
    const uint8_t *buf = NULL;
    size_t len = 0u;
    cart_err_t io_err = CART_OK;
    const cart_load_status_t st = host->cfg.loader.poll_load_body(
        host->cfg.loader.ctx, host->loading.load.id, &buf, &len, &io_err);
    if (st == CART_LOAD_PENDING) {
        host->load_polled = true;
        return false;
    }
    host->load_polled = false;

    const bool was_fb = host->loading.is_fallback;
    if (st == CART_LOAD_ERROR || !buf) {
        drop_target(host, &host->loading);
        start_recovery_or_stop(host, false, was_fb, CART_STOP_LOAD_FAILED);
        return true;
    }

    host->loading.load.buf = buf;
    const cart_runner_t *runner = target_runner(host, &host->loading);
    const cart_err_t lerr = runner->load(runner->ctx, buf, len);
    if (lerr != CART_OK) {
        drop_target(host, &host->loading);
        start_recovery_or_stop(host, false, was_fb, CART_STOP_LOAD_FAILED);
        return true;
    }

    cart_err_t aerr = CART_ERR_OVERFLOW;
    uint32_t new_gen = 0u;
    uint32_t grant = 0u;
    cart_lock(host);
    if (!host->shutting_down && host->next_app_gen < UINT32_MAX) {
        new_gen = host->next_app_gen + 1u;
        aerr = cart_mem_activate_locked(&host->ledger, new_gen, &host->loading.resources);
        if (aerr == CART_OK) {
            host->next_app_gen = new_gen;
            host->live_app_gen = new_gen;
            grant = host->ledger.stats.grant_bytes;
        }
    }
    cart_unlock(host);

    if (aerr != CART_OK) {
        runner->unload(runner->ctx);
        drop_target(host, &host->loading);
        start_recovery_or_stop(host, false, was_fb, CART_STOP_LOAD_FAILED);
        return true;
    }

    move_target(&host->active, &host->loading);
    host->active_loaded = true;
    host->active_grant_bytes = grant;
    host->state = CART_STATE_STARTING;
    return true;
}

static void finish_foreground_abnormal(cart_host_t *host, bool clean_exit)
{
    const bool was_fb = host->active.is_fallback;
    unload_active(host, false, false);
    start_recovery_or_stop(host, clean_exit,
                           clean_exit ? false : was_fb,
                           clean_exit ? CART_STOP_APP_EXITED : CART_STOP_APP_FAULT);
}

/* `before` is the clock read immediately before this first step or resume.
 * For a new event it is taken after the slot leave, lock and resource handling. */
static void run_event_step(cart_host_t *host,
                           const cart_event_t *ev_or_null,
                           bool is_start,
                           uint32_t insn_budget,
                           uint64_t pump_deadline,
                           uint64_t before)
{
    if (ev_or_null) init_event_clock(host, before);

    const uint64_t step_dl = cart_step_deadline(&host->event_clock, before, pump_deadline);
    const cart_runner_t *runner = target_runner(host, &host->active);
    const cart_step_status_t st = runner->step(
        runner->ctx, host, &host->guest_ops, ev_or_null, insn_budget, step_dl);
    const uint64_t after = cart_now_us(host);
    const uint64_t elapsed = (after > before) ? (after - before) : 0u;
    host->event_clock.exec_used_us = cart_add_us(host->event_clock.exec_used_us, elapsed);

    if (cart_event_expired(&host->event_clock, after)) {
        finish_foreground_abnormal(host, false);
        return;
    }

    switch (st) {
    case CART_STEP_WAITING:
        host->state = CART_STATE_RUNNING;
        break;
    case CART_STEP_BUDGET_HIT:
        host->state = is_start ? CART_STATE_STARTING_SLICE : CART_STATE_RUNNING_SLICE;
        break;
    case CART_STEP_EXITED:
        finish_foreground_abnormal(host, true);
        break;
    case CART_STEP_FAULT:
    default:
        finish_foreground_abnormal(host, false);
        break;
    }
}

/* START, which the STARTING state rebuilds on every attempt, or a NULL resume. */
static bool step_event(cart_host_t *host,
                       const cart_event_t *ev_or_null,
                       bool is_start,
                       uint32_t insn_budget,
                       uint64_t pump_deadline)
{
    const uint64_t before = cart_now_us(host);
    if (!ev_or_null && cart_event_expired(&host->event_clock, before)) {
        finish_foreground_abnormal(host, false);
        return true;
    }
    if (pump_deadline && before >= pump_deadline) return false;

    run_event_step(host, ev_or_null, is_start, insn_budget, pump_deadline, before);
    return true;
}

static bool dispatch_regular(cart_host_t *host, uint32_t insn_budget, uint64_t pump_deadline)
{
    const uint64_t now = cart_now_us(host);
    if (pump_deadline && now >= pump_deadline) return false;

    const bool has_fail = (host->launch_fail_slot.target_app_gen != 0u);
    cart_pick_t pick = CART_PICK_NONE;
    if (!has_fail) {
        bool has_fifo = false, has_ready = false;
        cart_lock(host);
        has_fifo = cart_event_has_queued_locked(host);
        has_ready = cart_async_has_ready_locked(host);
        cart_unlock(host);

        pick = cart_pick_regular(host->last_pick, has_fifo, has_ready);
        if (pick == CART_PICK_NONE) return false;
    }

    /* Prepare without leaving the original slot. Coalescing, capacity, switch,
     * shutdown and BUSY still see an undelivered event as queued. */
    const uint64_t before = cart_now_us(host);
    if (pump_deadline && before >= pump_deadline) return false;

    bool got = false;
    uint32_t ready_idx = 0u;
    cart_event_t prepared = {0};
    if (has_fail) {
        got = (host->live_app_gen != 0u &&
               host->live_app_gen == host->launch_fail_slot.target_app_gen);
        if (got) prepared = host->launch_fail_slot;
    } else if (pick == CART_PICK_FIFO) {
        cart_lock(host);
        got = cart_event_peek_locked(host, &prepared);
        cart_unlock(host);
    } else {
        got = cart_async_prepare_ready(host, &prepared, &ready_idx);
    }
    if (!got) {
        if (has_fail) host->launch_fail_slot = (cart_event_t){0};
        return false;
    }

    /* Lock waits and READY resource handling, including a full-table destructor,
     * finish before this read. An expired pump dispatches nothing; the next
     * pump reruns priority and rotation. cur_event is written only below. */
    const uint64_t ready_at = cart_now_us(host);
    if (pump_deadline && ready_at >= pump_deadline) return false;

    /* The commit lock wait itself can cross the pump deadline. Recheck after
     * that wait and before the event leaves its original slot. */
    if (has_fail) {
        const uint64_t commit_at = cart_now_us(host);
        if (pump_deadline && commit_at >= pump_deadline) return false;
        got = cart_take_launch_failure(&host->launch_fail_slot, host->live_app_gen, &host->cur_event);
    } else if (pick == CART_PICK_FIFO) {
        bool expired = false;
        cart_lock(host);
        got = cart_event_peek_locked(host, &prepared);
        if (got) {
            const uint64_t commit_at = cart_now_us(host);
            if (pump_deadline && commit_at >= pump_deadline) {
                expired = true;
            } else {
                got = cart_event_pop_locked(host, &host->cur_event);
            }
        }
        cart_unlock(host);
        if (expired) return false;
    } else {
        bool expired = false;
        cart_lock(host);
        got = cart_async_ready_slot_locked(host, ready_idx);
        if (got) {
            const uint64_t commit_at = cart_now_us(host);
            if (pump_deadline && commit_at >= pump_deadline) expired = true;
        }
        cart_unlock(host);
        if (!got || expired) return false;

        got = cart_async_materialize_ready(host, ready_idx, &prepared);
        if (!got) return false;

        /* Handle creation or a failed-create destructor can also cross the
         * deadline. The READY slot still owns the result until commit. */
        const uint64_t after_mat = cart_now_us(host);
        if (pump_deadline && after_mat >= pump_deadline) return false;
        bool commit_expired = false;
        got = cart_async_commit_ready(host, ready_idx, pump_deadline, &host->cur_event,
                                      &commit_expired);
        if (commit_expired) return false;
    }
    if (!got) return false;

    if (!has_fail) host->last_pick = pick;

    /* Event time starts at the first step, after commit waits and resource
     * handling. The slot leave above happens only after the last deadline check. */
    const uint64_t step_at = cart_now_us(host);
    run_event_step(host, &host->cur_event, false, insn_budget, pump_deadline, step_at);
    return true;
}

static void fill_pump_flags(cart_host_t *host, cart_pump_result_t *res)
{
    res->ui_dirty = host->ui_dirty;
    host->ui_dirty = false;
    res->stop_reason = host->stop_reason;

    if (host->shutting_down || host->stop_reason != CART_STOP_NONE) {
        res->needs_more = false;
        res->waiting_load = false;
        return;
    }

    const bool has_pending = (host->pending.load.id != 0u);
    const bool has_fail = (host->launch_fail_slot.target_app_gen != 0u &&
                           host->launch_fail_slot.target_app_gen == host->live_app_gen);
    const bool active_phase =
        host->state == CART_STATE_PAUSING || host->state == CART_STATE_PAUSING_SLICE ||
        host->state == CART_STATE_STARTING || host->state == CART_STATE_STARTING_SLICE ||
        host->state == CART_STATE_RUNNING_SLICE;

    bool has_regular = false;
    if (host->state == CART_STATE_RUNNING) {
        cart_lock(host);
        has_regular = cart_event_has_queued_locked(host) || cart_async_has_ready_locked(host);
        cart_unlock(host);
    }

    const bool has_unpolled_load =
        (host->cand.load.id != 0u && !host->cand_polled) ||
        (host->state == CART_STATE_LOADING && !host->load_polled);

    res->needs_more = has_pending || active_phase || has_unpolled_load ||
                      (host->state == CART_STATE_RUNNING && (has_fail || has_regular));
    res->waiting_load = !res->needs_more &&
                        (host->state == CART_STATE_LOADING || host->cand.load.id != 0u);
}

/* =========================================================================
 * Public Host API
 * ========================================================================= */
cart_host_t *cart_host_create(const cart_host_cfg_t *cfg)
{
    if (!cfg) return NULL;
    if (!cfg->sys.alloc_fn || !cfg->sys.free_fn || !cfg->sys.now_us ||
        !cfg->sys.lock_fn || !cfg->sys.unlock_fn) {
        return NULL;
    }
    if (cart_runners_first_arch(cfg->runners) == 0u) return NULL;
    if (!cfg->loader.begin_inspect || !cfg->loader.poll_inspect ||
        !cfg->loader.begin_load_body || !cfg->loader.poll_load_body ||
        !cfg->loader.release_load) {
        return NULL;
    }
    if (cfg->mode != CART_HOST_MODE_LAUNCHER && cfg->mode != CART_HOST_MODE_SINGLE_APP) {
        return NULL;
    }
    if (cfg->supported_abi_ver == 0u) return NULL;

    char home_id[CART_APP_ID_MAX] = {0};
    char fallback_id[CART_APP_ID_MAX] = {0};
    if (cfg->mode == CART_HOST_MODE_LAUNCHER) {
        if (!copy_id_checked(fallback_id, cfg->fallback_app_id)) return NULL;
        const char *home_src = cfg->home_app_id ? cfg->home_app_id : cfg->fallback_app_id;
        if (!copy_id_checked(home_id, home_src)) return NULL;
    }

    const uint32_t handle_cap = cfg->handle_table_cap ? cfg->handle_table_cap : CART_DEFAULT_HANDLE_CAP;
    const uint32_t event_cap  = cfg->event_queue_cap  ? cfg->event_queue_cap  : CART_DEFAULT_EVENT_CAP;
    const uint32_t async_cap  = cfg->async_table_cap  ? cfg->async_table_cap  : CART_DEFAULT_ASYNC_CAP;
    if (handle_cap > CART_MAX_HANDLE_CAP) return NULL;
    if (!cart_table_bytes_fit(handle_cap, sizeof(cart_handle_entry_t), SIZE_MAX) ||
        !cart_table_bytes_fit(event_cap, sizeof(cart_event_t), SIZE_MAX) ||
        !cart_table_bytes_fit(async_cap, sizeof(cart_async_slot_t), SIZE_MAX)) {
        return NULL;
    }

    cart_host_t *host = (cart_host_t *)cfg->sys.alloc_fn(cfg->sys.ctx, sizeof(*host));
    if (!host) return NULL;
    memset(host, 0, sizeof(*host));

    host->cfg = *cfg;
    host->handle_cap = handle_cap;
    host->event_cap = event_cap;
    host->async_cap = async_cap;
    memcpy(host->home_id, home_id, sizeof(host->home_id));
    memcpy(host->fallback_id, fallback_id, sizeof(host->fallback_id));
    host->cfg.home_app_id = host->home_id[0] ? host->home_id : NULL;
    host->cfg.fallback_app_id = host->fallback_id[0] ? host->fallback_id : NULL;

    host->handles = (cart_handle_entry_t *)cfg->sys.alloc_fn(
        cfg->sys.ctx, (size_t)handle_cap * sizeof(*host->handles));
    if (!host->handles) {
        cfg->sys.free_fn(cfg->sys.ctx, host);
        return NULL;
    }
    host->events = (cart_event_t *)cfg->sys.alloc_fn(
        cfg->sys.ctx, (size_t)event_cap * sizeof(*host->events));
    if (!host->events) {
        cfg->sys.free_fn(cfg->sys.ctx, host->handles);
        cfg->sys.free_fn(cfg->sys.ctx, host);
        return NULL;
    }
    host->async_slots = (cart_async_slot_t *)cfg->sys.alloc_fn(
        cfg->sys.ctx, (size_t)async_cap * sizeof(*host->async_slots));
    if (!host->async_slots) {
        cfg->sys.free_fn(cfg->sys.ctx, host->events);
        cfg->sys.free_fn(cfg->sys.ctx, host->handles);
        cfg->sys.free_fn(cfg->sys.ctx, host);
        return NULL;
    }

    memset(host->events, 0, (size_t)event_cap * sizeof(*host->events));
    memset(host->async_slots, 0, (size_t)async_cap * sizeof(*host->async_slots));
    cart_handle_init_table(host);

    host->ledger.cfg = &host->cfg;
    host->ledger.services = host->services;

    host->guest_ops = (cart_guest_ops_t){
        .svc_bind    = guest_svc_bind,
        .svc_call    = guest_svc_call,
        .svc_start   = guest_svc_start,
        .handle_drop = guest_handle_drop,
        .blob_read   = guest_blob_read,
        .launch_app  = guest_launch_app,
        .log_msg     = guest_log_msg
    };
    host->state = CART_STATE_IDLE;
    host->stop_reason = CART_STOP_NONE;
    return host;
}

void cart_host_shutdown(cart_host_t *host)
{
    if (!host) return;
    unload_active(host, false, true);
    host->stop_reason = CART_STOP_SHUTDOWN;
    host->state = CART_STATE_STOPPED;
}

static bool memory_settled(cart_host_t *host)
{
    cart_mem_stats_t s;
    if (cart_mem_snapshot(&host->ledger, &s) != CART_OK) return false;
    return !s.app_pool.reserved_bytes && !s.app_pool.committed_bytes &&
           !s.system.reserved_bytes && !s.system.committed_bytes &&
           !s.background.reserved_bytes && !s.background.committed_bytes;
}

cart_err_t cart_host_destroy(cart_host_t *host)
{
    if (!host) return CART_ERR_INVALID;
    if (!host->shutting_down) cart_host_shutdown(host);
    cart_handle_reap_scope(host, CART_SCOPE_SYSTEM);

    /* A live ticket will still be released into this ledger. Keeping the host
     * allocated turns a broken teardown into a visible leak, not a use-after-free. */
    if (!memory_settled(host)) return CART_ERR_BUSY;

    void (*free_fn)(void *, void *) = host->cfg.sys.free_fn;
    void *ctx = host->cfg.sys.ctx;
    free_fn(ctx, host->async_slots);
    free_fn(ctx, host->events);
    free_fn(ctx, host->handles);
    free_fn(ctx, host);
    return CART_OK;
}

cart_mem_ledger_t *cart_host_memory(cart_host_t *host)
{
    return host ? &host->ledger : NULL;
}

cart_err_t cart_register_service(cart_host_t *host,
                                 const cart_service_t *svc,
                                 uint16_t *out_svc_id)
{
    if (!host || !svc || !svc->name || svc->version == 0u) return CART_ERR_INVALID;
    const char *end = memchr(svc->name, 0, CART_SVC_NAME_MAX);
    if (!end || end == svc->name) return CART_ERR_INVALID;
    if (host->shutting_down) return CART_ERR_STALE;

    for (uint16_t i = 0; i < host->service_count; ++i) {
        if (host->services[i] &&
            host->services[i]->version == svc->version &&
            strcmp(host->services[i]->name, svc->name) == 0) {
            return CART_ERR_BUSY;
        }
    }
    if (host->service_count >= CART_SERVICE_CAP) return CART_ERR_NOMEM;

    const uint16_t slot = host->service_count++;
    host->services[slot] = svc;
    if (out_svc_id) *out_svc_id = (uint16_t)(slot + 1u);
    return CART_OK;
}

cart_err_t cart_bind_service(cart_host_t *host,
                             const char *name,
                             uint16_t major_ver,
                             uint16_t *out_svc_id)
{
    if (!host || !name || !out_svc_id || major_ver == 0u) return CART_ERR_INVALID;
    const char *end = memchr(name, 0, CART_SVC_NAME_MAX);
    if (!end || end == name) return CART_ERR_INVALID;

    const char *app_id = host->live_app_gen ? host->active.app_id : NULL;
    return cart_service_check_dep(host, app_id, name, major_ver, out_svc_id, NULL);
}

void cart_host_mark_ui_dirty(cart_host_t *host)
{
    if (host) host->ui_dirty = true;
}

uint32_t cart_host_app_gen(const cart_host_t *host)
{
    if (!host) return 0u;
    cart_lock(host);
    const uint32_t gen = host->live_app_gen;
    cart_unlock(host);
    return gen;
}

const char *cart_host_app_id(const cart_host_t *host)
{
    return cart_host_app_gen(host) != 0u ? host->active.app_id : NULL;
}

static cart_err_t request_switch_internal(cart_host_t *host,
                                          const char *app_id,
                                          const uint8_t *args,
                                          size_t args_len,
                                          bool from_guest,
                                          bool is_fallback,
                                          bool *inspect_rejected)
{
    if (inspect_rejected) *inspect_rejected = false;
    if (!host) return CART_ERR_INVALID;
    if (host->shutting_down || host->stop_reason != CART_STOP_NONE) return CART_ERR_STALE;

    if (host->cfg.mode == CART_HOST_MODE_SINGLE_APP && host->single_app_started) {
        return CART_ERR_DENIED;
    }

    cart_err_t id_err = CART_OK;
    if (!validate_id_len(app_id, &id_err)) return id_err;
    if (args_len > CART_LAUNCH_ARGS_MAX) return CART_ERR_OVERFLOW;
    if (args_len > 0u && !args) return CART_ERR_INVALID;

    if (!is_fallback) {
        if (host->cand.load.id || host->pending.load.id || host->loading.load.id ||
            host->state == CART_STATE_PAUSING || host->state == CART_STATE_PAUSING_SLICE ||
            host->launch_fail_slot.target_app_gen != 0u) {
            return CART_ERR_BUSY;
        }
    }

    const uint32_t load_id = alloc_load_id(host);
    const cart_err_t berr = host->cfg.loader.begin_inspect(host->cfg.loader.ctx, app_id, load_id);
    if (berr != CART_OK) {
        host->last_preflight_diag = (cart_preflight_diag_t){
            .reason = CART_PF_LOAD_ERROR,
            .io_err = berr
        };
        (void)copy_id_checked(host->last_preflight_diag.app_id, app_id);
        if (inspect_rejected) *inspect_rejected = true;
        return berr;
    }

    const bool eff_fallback =
        is_fallback ||
        (host->cfg.mode == CART_HOST_MODE_LAUNCHER && strcmp(app_id, host->fallback_id) == 0);

    host->cand = (cart_target_t){
        .args_len      = (uint16_t)args_len,
        .from_guest    = from_guest,
        .is_fallback   = eff_fallback,
        .requester_gen = from_guest ? host->live_app_gen : 0u,
        .load          = {.id = load_id, .buf = NULL}
    };
    host->cand_polled = false;
    (void)copy_id_checked(host->cand.app_id, app_id);
    if (args_len > 0u) memcpy(host->cand.args, args, args_len);

    if (host->cfg.mode == CART_HOST_MODE_SINGLE_APP) {
        host->single_app_started = true;
    }
    return CART_OK;
}

cart_err_t cart_host_request_switch(cart_host_t *host,
                                    const char *app_id,
                                    const uint8_t *args,
                                    size_t args_len)
{
    return request_switch_internal(host, app_id, args, args_len, false, false, NULL);
}

cart_err_t cart_host_start(cart_host_t *host,
                           const char *app_id,
                           const uint8_t *args,
                           size_t args_len)
{
    if (!host) return CART_ERR_INVALID;
    if (host->shutting_down || host->stop_reason != CART_STOP_NONE) return CART_ERR_STALE;
    if (host->active_loaded || host->live_app_gen != 0u || host->cand.load.id ||
        host->pending.load.id || host->loading.load.id) {
        return CART_ERR_BUSY;
    }

    bool inspect_rejected = false;
    const cart_err_t err =
        request_switch_internal(host, app_id, args, args_len, false, false, &inspect_rejected);
    if (err == CART_OK) return CART_OK;

    /* Only this call's inspect rejection is an unaccepted first request.
     * Validation errors never called begin_inspect. Historical diagnostics
     * stay available for queries and do not decide fallback or stop. */
    if (!inspect_rejected) return err;

    if (host->cfg.mode == CART_HOST_MODE_SINGLE_APP) {
        host->stop_reason = CART_STOP_PREFLIGHT_FAILED;
        host->state = CART_STATE_STOPPED;
        return err;
    }

    const bool first_was_fallback =
        host->fallback_id[0] != '\0' && strcmp(app_id, host->fallback_id) == 0;
    if (first_was_fallback) {
        host->stop_reason = CART_STOP_FALLBACK_FAILED;
        host->state = CART_STATE_STOPPED;
        return err;
    }

    const cart_err_t fb =
        request_switch_internal(host, host->fallback_id, NULL, 0u, false, true, NULL);
    if (fb != CART_OK) {
        host->stop_reason = CART_STOP_FALLBACK_FAILED;
        host->state = CART_STATE_STOPPED;
    }
    return err;
}

const cart_preflight_diag_t *cart_host_last_preflight_diag(const cart_host_t *host)
{
    return host ? &host->last_preflight_diag : NULL;
}

cart_pump_result_t cart_host_pump(cart_host_t *host,
                                  uint32_t insn_budget,
                                  uint32_t max_time_us)
{
    cart_pump_result_t res = {0};
    if (!host) return res;

    if (host->shutting_down || host->stop_reason != CART_STOP_NONE) {
        fill_pump_flags(host, &res);
        return res;
    }

    const uint64_t pump_start = cart_now_us(host);
    const uint64_t pump_deadline = cart_deadline_us(pump_start, max_time_us);

    if (poll_candidate_preflight(host)) {
        res.did_work = true;
    }
    if (host->stop_reason != CART_STOP_NONE) {
        fill_pump_flags(host, &res);
        return res;
    }

    switch (host->state) {
    case CART_STATE_IDLE:
        if (host->pending.load.id) {
            begin_loading_pending(host);
            res.did_work = true;
        }
        break;

    case CART_STATE_PAUSING:
    case CART_STATE_PAUSING_SLICE:
        if (step_pause(host, insn_budget, pump_deadline)) res.did_work = true;
        break;

    case CART_STATE_LOADING:
        if (step_loading(host)) res.did_work = true;
        break;

    case CART_STATE_STARTING: {
        const uint64_t now = cart_now_us(host);
        if (!pump_deadline || now < pump_deadline) {
            host->cur_event = (cart_event_t){
                .type           = CART_EV_APP_START,
                .target_app_gen = host->live_app_gen,
                .arg0           = host->active_grant_bytes,
                .payload_len    = host->active.args_len
            };
            if (host->active.args_len > 0u) {
                memcpy(host->cur_event.payload, host->active.args, host->active.args_len);
            }
            if (step_event(host, &host->cur_event, true, insn_budget, pump_deadline)) {
                res.did_work = true;
            }
        }
        break;
    }

    case CART_STATE_STARTING_SLICE:
        if (step_event(host, NULL, true, insn_budget, pump_deadline)) res.did_work = true;
        break;

    case CART_STATE_RUNNING_SLICE:
        if (step_event(host, NULL, false, insn_budget, pump_deadline)) res.did_work = true;
        break;

    case CART_STATE_RUNNING:
        if (host->pending.load.id) {
            enter_pause_or_load(host);
            res.did_work = true;
        } else if (dispatch_regular(host, insn_budget, pump_deadline)) {
            res.did_work = true;
        }
        break;

    case CART_STATE_STOPPED:
    default:
        break;
    }

    fill_pump_flags(host, &res);
    return res;
}
