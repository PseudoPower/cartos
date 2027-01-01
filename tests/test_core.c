/* Comprehensive M1 offline unit & concurrency regressions for CartOS Core:
 * Covers T00 (OOM rollback/budget), T01-T14 (R1 + R2), and T18-T21 host integration. */
#include "cart_host.h"
#include "cart_rules.h"
#include "cart_types_internal.h"
#include "mock_loader.h"
#include "mock_runner.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

#define KIB 1024u
#define MIB (1024u * 1024u)

/* =========================================================================
 * Shared Test Harness: Tracked Allocator + Controllable Clock + Mutex HAL
 * ========================================================================= */
typedef struct alloc_hdr {
    size_t size;
} alloc_hdr_t;

typedef struct {
    pthread_mutex_t mu;
    pthread_mutex_t alloc_mu;
    uint64_t        now_us;
    uint32_t        wake_calls;
    uint32_t        alloc_calls;
    uint32_t        free_calls;
    size_t          live_bytes;
    size_t          peak_bytes;
    int             fail_on_alloc; /* >0: fail on N-th alloc (1-based) */
    uint64_t        script_base_us;
    const uint32_t *script;        /* offsets returned by the next HAL clock reads */
    uint32_t        script_left;
    uint32_t        lock_wait_us;  /* added on lock once now_us >= lock_wait_after_us */
    uint64_t        lock_wait_after_us;
    uint32_t        lock_calls;
    uint32_t        lock_wait_on_nth; /* 0 = every qualifying lock; else 1-based call */
    uint32_t        fill_handle_on_nth;
    cart_host_t    *hook_host;
    uint8_t         hook_obj;
} test_env_t;

static void *env_alloc(void *ctx, size_t size)
{
    test_env_t *e = (test_env_t *)ctx;
    pthread_mutex_lock(&e->alloc_mu);
    ++e->alloc_calls;
    if (e->fail_on_alloc > 0 && (int)e->alloc_calls == e->fail_on_alloc) {
        pthread_mutex_unlock(&e->alloc_mu);
        return NULL;
    }
    alloc_hdr_t *hdr = (alloc_hdr_t *)malloc(sizeof(alloc_hdr_t) + size);
    if (!hdr) {
        pthread_mutex_unlock(&e->alloc_mu);
        return NULL;
    }
    hdr->size = size;
    e->live_bytes += size;
    if (e->live_bytes > e->peak_bytes) e->peak_bytes = e->live_bytes;
    pthread_mutex_unlock(&e->alloc_mu);
    return hdr + 1;
}

static void env_free(void *ctx, void *ptr)
{
    if (!ptr) return;
    test_env_t *e = (test_env_t *)ctx;
    alloc_hdr_t *hdr = ((alloc_hdr_t *)ptr) - 1;
    pthread_mutex_lock(&e->alloc_mu);
    ++e->free_calls;
    assert(e->live_bytes >= hdr->size);
    e->live_bytes -= hdr->size;
    pthread_mutex_unlock(&e->alloc_mu);
    free(hdr);
}

static uint64_t env_now_us(void *ctx)
{
    test_env_t *e = (test_env_t *)ctx;
    pthread_mutex_lock(&e->alloc_mu);
    const uint64_t v = e->now_us;
    pthread_mutex_unlock(&e->alloc_mu);
    return v;
}

/* Only Core reads the clock through the HAL, so a script can move time between
 * two reads inside one pump. Afterwards the clock stays at the last offset. */
static uint64_t env_hal_now_us(void *ctx)
{
    test_env_t *e = (test_env_t *)ctx;
    pthread_mutex_lock(&e->alloc_mu);
    if (e->script_left > 0u) {
        e->now_us = e->script_base_us + *e->script++;
        --e->script_left;
    }
    const uint64_t v = e->now_us;
    pthread_mutex_unlock(&e->alloc_mu);
    return v;
}

static void env_advance_us(test_env_t *e, uint64_t delta)
{
    pthread_mutex_lock(&e->alloc_mu);
    e->now_us += delta;
    pthread_mutex_unlock(&e->alloc_mu);
}

static void env_lock(void *ctx)
{
    test_env_t *e = (test_env_t *)ctx;
    assert(pthread_mutex_lock(&e->mu) == 0);
    pthread_mutex_lock(&e->alloc_mu);
    ++e->lock_calls;
    if (e->lock_wait_us != 0u &&
        (e->lock_wait_on_nth == 0u || e->lock_calls == e->lock_wait_on_nth) &&
        e->now_us >= e->lock_wait_after_us) {
        e->now_us += e->lock_wait_us;
    }
    const bool fill = e->fill_handle_on_nth != 0u && e->lock_calls == e->fill_handle_on_nth &&
                      e->hook_host != NULL;
    cart_host_t *hook_host = e->hook_host;
    pthread_mutex_unlock(&e->alloc_mu);
    if (fill) {
        (void)cart_handle_create(hook_host, CART_TYPE_SURFACE, CART_SCOPE_APP,
                                 &e->hook_obj, NULL, NULL);
    }
}

static void env_unlock(void *ctx)
{
    test_env_t *e = (test_env_t *)ctx;
    assert(pthread_mutex_unlock(&e->mu) == 0);
}

static void env_wake(void *ctx)
{
    test_env_t *e = (test_env_t *)ctx;
    pthread_mutex_lock(&e->alloc_mu);
    ++e->wake_calls;
    pthread_mutex_unlock(&e->alloc_mu);
}

static void env_init(test_env_t *e)
{
    memset(e, 0, sizeof(*e));
    assert(pthread_mutex_init(&e->mu, NULL) == 0);
    assert(pthread_mutex_init(&e->alloc_mu, NULL) == 0);
}

static void env_destroy(test_env_t *e)
{
    assert(e->live_bytes == 0u);
    assert(pthread_mutex_destroy(&e->mu) == 0);
    assert(pthread_mutex_destroy(&e->alloc_mu) == 0);
}

static cart_sys_hal_t env_hal(test_env_t *e)
{
    return (cart_sys_hal_t){
        .ctx          = e,
        .alloc_fn     = env_alloc,
        .free_fn      = env_free,
        .now_us       = env_hal_now_us,
        .lock_fn      = env_lock,
        .unlock_fn    = env_unlock,
        .wake_host_fn = env_wake
    };
}

static void init_default_cfg(cart_host_cfg_t *cfg,
                             test_env_t *e,
                             mock_runner_t *r,
                             mock_loader_t *l)
{
    *cfg = (cart_host_cfg_t){
        .sys                   = env_hal(e),
        .runners[CART_ARCH_NATIVE] = mock_runner_interface(r),
        .loader                = mock_loader_interface(l),
        .mode                  = CART_HOST_MODE_LAUNCHER,
        .home_app_id           = "home",
        .fallback_app_id       = "fallback",
        .supported_abi_ver     = 1u,
        .max_app_ram_bytes     = 256u * KIB,
        .max_app_image_bytes   = 128u * KIB,
        .memory                = {
            .max_app_host_bytes    = 4u * MIB,
            .app_pool_bytes        = 4u * MIB,
            .system_pool_bytes     = 1u * MIB,
            .background_pool_bytes = 512u * KIB
        },
        .event_wall_timeout_ms = 300u,
        .event_exec_timeout_ms = 100u,
        .pause_budget_insns    = 20000u,
        .pause_wall_timeout_ms = 30u,
        .event_queue_cap       = 0u,
        .async_table_cap       = 0u,
        .handle_table_cap      = 0u
    };
}

/* Makes the given runner the only one, for that architecture. */
static void cfg_only_runner(cart_host_cfg_t *cfg, mock_runner_t *r, cart_arch_t arch)
{
    memset(cfg->runners, 0, sizeof(cfg->runners));
    cfg->runners[arch] = mock_runner_interface(r);
}

/* Copied-image fixtures are RV32IM. Promote every registered app so a mixed
 * XIP fallback can still load on the same host. */
static void loader_use_rv32im(mock_loader_t *l)
{
    for (uint32_t i = 0; i < l->app_count; ++i) {
        mock_app_entry_t *e = &l->apps[i];
        e->manifest.arch = CART_ARCH_RV32IM;
        e->manifest.image_bytes = e->is_xip ? 0u : (uint32_t)e->image_len;
    }
}

static cart_err_t post_ev(cart_host_t *host,
                          uint16_t type,
                          uint16_t src_svc,
                          uint32_t target_gen,
                          uint32_t coalesce_key,
                          uint32_t arg0,
                          int32_t arg1)
{
    const cart_event_t ev = {
        .type           = type,
        .source_svc_id  = src_svc,
        .target_app_gen = target_gen,
        .coalesce_key   = coalesce_key,
        .arg0           = arg0,
        .arg1           = arg1
    };
    return cart_post_event(host, &ev);
}

static void pump_until_running(cart_host_t *host, uint32_t max_pumps)
{
    for (uint32_t i = 0; i < max_pumps; ++i) {
        const cart_pump_result_t r = cart_host_pump(host, 50000u, 4000u);
        if (!r.needs_more && !r.waiting_load) break;
    }
}

/* Pump entry reads 0, the dispatch check reads 3999, the check before the step
 * reads 4000. A 4000 us pump expires in between, a 4001 us pump does not.
 * The second script expires after the R4 dequeue point instead. */
static cart_pump_result_t pump_with_clock_reads(cart_host_t *host, test_env_t *e,
                                                uint32_t max_time_us,
                                                const uint32_t *reads, uint32_t nreads)
{
    pthread_mutex_lock(&e->alloc_mu);
    e->script_base_us = e->now_us;
    e->script = reads;
    e->script_left = nreads;
    e->lock_calls = 0u;
    pthread_mutex_unlock(&e->alloc_mu);
    const cart_pump_result_t r = cart_host_pump(host, 50000u, max_time_us);
    pthread_mutex_lock(&e->alloc_mu);
    const uint32_t left = e->script_left;
    pthread_mutex_unlock(&e->alloc_mu);
    assert(left == 0u);
    return r;
}

static cart_pump_result_t pump_across_deadline(cart_host_t *host, test_env_t *e, uint32_t max_time_us)
{
    static const uint32_t reads[] = {0u, 3999u, 4000u};
    return pump_with_clock_reads(host, e, max_time_us, reads, 3u);
}

static cart_pump_result_t pump_after_dequeue_deadline(cart_host_t *host, test_env_t *e,
                                                      uint32_t max_time_us)
{
    static const uint32_t reads[] = {0u, 3998u, 3999u, 4000u};
    return pump_with_clock_reads(host, e, max_time_us, reads, 4u);
}

static cart_pump_result_t pump_t04_deadline(cart_host_t *host, test_env_t *e,
                                            uint32_t max_time_us, bool after_dequeue)
{
    return after_dequeue ? pump_after_dequeue_deadline(host, e, max_time_us)
                         : pump_across_deadline(host, e, max_time_us);
}

static uint32_t count_logged(const mock_runner_t *r, uint16_t type)
{
    uint32_t n = 0u;
    for (uint32_t i = 0; i < r->log_count; ++i) {
        if (!r->log[i].is_resume && r->log[i].ev.type == type) ++n;
    }
    return n;
}

/* Global reusable static fixtures (keeps test function stack frames < 512 B). */
static test_env_t      g_env;
static mock_runner_t   g_runner;
static mock_loader_t   g_loader;
static cart_host_cfg_t g_cfg;
static const uint8_t   g_img_a[]    = {'A', 1, 2, 3};
static const uint8_t g_img_b[]    = {'B', 4, 5, 6};
static const uint8_t g_img_c[]    = {'C', 7, 8, 9};
static const uint8_t g_img_home[] = {'H', 10};
static const uint8_t g_img_fb[]   = {'F', 11};

/* =========================================================================
 * T00: Host Creation OOM Rollback, Invalid Configs & Zero Runtime Allocation
 * ========================================================================= */
static void test_t00_create_oom_and_zero_runtime_alloc(void)
{
    env_init(&g_env);
    mock_runner_init(&g_runner, NULL, NULL);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    assert(cart_host_create(NULL) == NULL);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.fallback_app_id = NULL;
    assert(cart_host_create(&g_cfg) == NULL);
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.handle_table_cap = 70000u;
    assert(cart_host_create(&g_cfg) == NULL);
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.supported_abi_ver = 0u;
    assert(cart_host_create(&g_cfg) == NULL);
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_env.alloc_calls = 0u;
    memset(g_cfg.runners, 0, sizeof(g_cfg.runners)); /* nothing can run */
    assert(cart_host_create(&g_cfg) == NULL);
    g_cfg.runners[0] = mock_runner_interface(&g_runner); /* no such architecture */
    assert(cart_host_create(&g_cfg) == NULL);
    g_cfg.runners[CART_ARCH_NATIVE] = mock_runner_interface(&g_runner);
    assert(cart_host_create(&g_cfg) == NULL);
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.runners[CART_ARCH_RV32IM] = mock_runner_interface(&g_runner);
    g_cfg.runners[CART_ARCH_RV32IM].unload = NULL; /* partly filled */
    assert(cart_host_create(&g_cfg) == NULL);
    assert(g_env.alloc_calls == 0u);
    assert(g_env.live_bytes == 0u);

    /* R3-7: cap * slot size must fit size_t. 64-bit hosts cannot pass a
     * uint32_t count that overflows SIZE_MAX, so also check the helper
     * against a 32-bit size_t ceiling. */
    {
        const size_t handle_slot = sizeof(cart_handle_entry_t);
        const size_t event_slot = sizeof(cart_event_t);
        const size_t async_slot = sizeof(cart_async_slot_t);
        const uint32_t handle_max32 = (uint32_t)((size_t)UINT32_MAX / handle_slot);
        const uint32_t event_max32 = (uint32_t)((size_t)UINT32_MAX / event_slot);
        const uint32_t async_max32 = (uint32_t)((size_t)UINT32_MAX / async_slot);

        assert(cart_table_bytes_fit(handle_max32, handle_slot, (size_t)UINT32_MAX));
        assert(!cart_table_bytes_fit(handle_max32 + 1u, handle_slot, (size_t)UINT32_MAX));
        assert(cart_table_bytes_fit(event_max32, event_slot, (size_t)UINT32_MAX));
        assert(!cart_table_bytes_fit(event_max32 + 1u, event_slot, (size_t)UINT32_MAX));
        assert(cart_table_bytes_fit(async_max32, async_slot, (size_t)UINT32_MAX));
        assert(!cart_table_bytes_fit(async_max32 + 1u, async_slot, (size_t)UINT32_MAX));
        assert(!cart_table_bytes_fit(1u, 0u, SIZE_MAX));
        assert(cart_table_bytes_fit(CART_DEFAULT_HANDLE_CAP, handle_slot, SIZE_MAX));
        assert(cart_table_bytes_fit(CART_DEFAULT_EVENT_CAP, event_slot, SIZE_MAX));
        assert(cart_table_bytes_fit(CART_DEFAULT_ASYNC_CAP, async_slot, SIZE_MAX));
        assert(cart_table_bytes_fit(UINT32_MAX, handle_slot, SIZE_MAX) ==
               (SIZE_MAX / handle_slot >= (size_t)UINT32_MAX));
        assert(cart_table_bytes_fit(UINT32_MAX, event_slot, SIZE_MAX) ==
               (SIZE_MAX / event_slot >= (size_t)UINT32_MAX));
        assert(cart_table_bytes_fit(UINT32_MAX, async_slot, SIZE_MAX) ==
               (SIZE_MAX / async_slot >= (size_t)UINT32_MAX));
    }

#if SIZE_MAX == UINT32_MAX
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_env.alloc_calls = 0u;
    g_cfg.handle_table_cap = (uint32_t)(SIZE_MAX / sizeof(cart_handle_entry_t)) + 1u;
    if (g_cfg.handle_table_cap != 0u) {
        assert(cart_host_create(&g_cfg) == NULL);
        assert(g_env.alloc_calls == 0u);
        assert(g_env.live_bytes == 0u);
    }
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_env.alloc_calls = 0u;
    g_cfg.event_queue_cap = (uint32_t)(SIZE_MAX / sizeof(cart_event_t)) + 1u;
    if (g_cfg.event_queue_cap != 0u) {
        assert(cart_host_create(&g_cfg) == NULL);
        assert(g_env.alloc_calls == 0u);
        assert(g_env.live_bytes == 0u);
    }
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_env.alloc_calls = 0u;
    g_cfg.async_table_cap = (uint32_t)(SIZE_MAX / sizeof(cart_async_slot_t)) + 1u;
    if (g_cfg.async_table_cap != 0u) {
        assert(cart_host_create(&g_cfg) == NULL);
        assert(g_env.alloc_calls == 0u);
        assert(g_env.live_bytes == 0u);
    }
#endif

    /* Fail each of the 4 internal allocations in turn; verify full rollback. */
    for (int fail_at = 1; fail_at <= 4; ++fail_at) {
        g_env.alloc_calls = 0u;
        g_env.fail_on_alloc = fail_at;
        init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
        assert(cart_host_create(&g_cfg) == NULL);
        assert(g_env.live_bytes == 0u);
    }

    g_env.fail_on_alloc = 0;
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    const uint32_t allocs_after_init = g_env.alloc_calls;

    assert(cart_host_request_switch(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(cart_host_app_gen(host) == 1u);
    assert(g_env.alloc_calls == allocs_after_init); /* zero post-init allocations */

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    assert(mock_loader_live_count(&g_loader) == 0u);
    env_destroy(&g_env);
}

/* =========================================================================
 * T01: Handle Generation (UAF), Type Check, APP vs SYSTEM Scope
 * ========================================================================= */
typedef struct {
    int      tag;
    uint32_t dtor_calls;
} test_obj_t;

static void obj_dtor(void *ptr, void *ctx)
{
    test_obj_t *o = (test_obj_t *)ptr;
    uint32_t *total = (uint32_t *)ctx;
    ++o->dtor_calls;
    if (total) ++(*total);
}

static void test_t01_handle_gen_type_scope(void)
{
    env_init(&g_env);
    mock_runner_init(&g_runner, NULL, NULL);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);
    mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.handle_table_cap = 2u;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);

    assert(cart_host_request_switch(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);

    uint32_t total_dtors = 0u;
    test_obj_t o1 = {.tag = 1}, o2 = {.tag = 2}, o3 = {.tag = 3};
    const cart_handle_t h1 = cart_handle_create(host, CART_TYPE_USER + 1u, CART_SCOPE_APP, &o1, obj_dtor, &total_dtors);
    const cart_handle_t h_sys = cart_handle_create(host, CART_TYPE_USER + 2u, CART_SCOPE_SYSTEM, &o2, obj_dtor, &total_dtors);
    assert(h1 != CART_HANDLE_INVALID && h_sys != CART_HANDLE_INVALID);
    /* Capacity 2 is now full. */
    assert(cart_handle_create(host, CART_TYPE_USER + 1u, CART_SCOPE_APP, &o3, obj_dtor, &total_dtors) == CART_HANDLE_INVALID);

    assert(cart_handle_get(host, h1, CART_TYPE_USER + 1u) == &o1);
    assert(cart_handle_get(host, h1, CART_TYPE_USER + 2u) == NULL); /* wrong type */

    /* Release h1 and reuse same slot for o3: stale h1 must NOT resolve to o3! */
    assert(cart_handle_release(host, h1) == CART_OK);
    assert(o1.dtor_calls == 1u);
    assert(cart_handle_get(host, h1, CART_TYPE_USER + 1u) == NULL);
    assert(cart_handle_release(host, h1) == CART_ERR_NOT_FOUND);

    const cart_handle_t h3 = cart_handle_create(host, CART_TYPE_USER + 1u, CART_SCOPE_APP, &o3, obj_dtor, &total_dtors);
    assert(h3 != CART_HANDLE_INVALID && h3 != h1);
    assert((h3 & 0xFFFFu) == (h1 & 0xFFFFu)); /* reused slot, bumped generation */
    assert(cart_handle_get(host, h1, CART_TYPE_USER + 1u) == NULL);
    assert(cart_handle_get(host, h3, CART_TYPE_USER + 1u) == &o3);

    /* Switch to appB: APP handle h3 reaped, SYSTEM handle h_sys survives! */
    assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(o3.dtor_calls == 1u);
    assert(cart_handle_get(host, h3, CART_TYPE_USER + 1u) == NULL);
    assert(o2.dtor_calls == 0u);
    assert(cart_handle_get(host, h_sys, CART_TYPE_USER + 2u) == &o2);

    cart_host_shutdown(host);
    assert(o2.dtor_calls == 0u); /* SYSTEM handle reaped at destroy, not shutdown */
    assert(cart_host_destroy(host) == CART_OK);
    assert(o2.dtor_calls == 1u && total_dtors == 3u);
    env_destroy(&g_env);
}

/* R3-4: the guest primitive returns APP handles only; SYSTEM objects stay host-owned. */
typedef struct {
    cart_err_t    drop_rc;
    uint32_t      drop_calls;
} t01_guest_t;

static void t01_unlocked_dtor(void *ptr, void *ctx)
{
    assert(pthread_mutex_trylock(&g_env.mu) == 0); /* dtor must run outside the host lock */
    assert(pthread_mutex_unlock(&g_env.mu) == 0);
    obj_dtor(ptr, ctx);
}

static cart_step_status_t t01_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                   const cart_guest_ops_t *ops, const cart_event_t *ev,
                                   uint32_t insn, uint64_t dl)
{
    (void)r; (void)insn; (void)dl;
    t01_guest_t *g = (t01_guest_t *)ctx;
    if (ev && ev->type == CART_EV_UI) {
        g->drop_rc = ops->handle_drop(host, ev->handle);
        ++g->drop_calls;
    }
    return CART_STEP_WAITING;
}

static cart_err_t t01_guest_drop(cart_host_t *host, t01_guest_t *g, cart_handle_t h)
{
    const cart_event_t ev = {
        .type = CART_EV_UI, .target_app_gen = cart_host_app_gen(host), .handle = h
    };
    const uint32_t calls = g->drop_calls;
    assert(cart_post_event(host, &ev) == CART_OK);
    pump_until_running(host, 8u);
    assert(g->drop_calls == calls + 1u);
    return g->drop_rc;
}

static void test_t01_guest_drop_app_scope_only(void)
{
    env_init(&g_env);
    static t01_guest_t guest;
    memset(&guest, 0, sizeof(guest));
    mock_runner_init(&g_runner, t01_step, &guest);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);
    mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.handle_table_cap = 2u;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_host_request_switch(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);

    const uint16_t type = CART_TYPE_USER + 1u;
    test_obj_t sys = {.tag = 1}, app = {.tag = 2}, sys2 = {.tag = 3};
    const cart_handle_t h_sys = cart_handle_create(host, type, CART_SCOPE_SYSTEM, &sys, t01_unlocked_dtor, NULL);
    const cart_handle_t h_app = cart_handle_create(host, type, CART_SCOPE_APP, &app, t01_unlocked_dtor, NULL);
    assert(h_sys != CART_HANDLE_INVALID && h_app != CART_HANDLE_INVALID);

    /* SYSTEM handle delivered by an event: rejected, still live, not destroyed */
    assert(t01_guest_drop(host, &guest, h_sys) == CART_ERR_DENIED);
    assert(sys.dtor_calls == 0u);
    assert(cart_handle_get(host, h_sys, type) == &sys);

    /* APP handle still works once; stale and invalid IDs keep their results */
    assert(t01_guest_drop(host, &guest, h_app) == CART_OK);
    assert(app.dtor_calls == 1u && cart_handle_get(host, h_app, type) == NULL);
    assert(t01_guest_drop(host, &guest, h_app) == CART_ERR_NOT_FOUND);
    assert(t01_guest_drop(host, &guest, CART_HANDLE_INVALID) == CART_ERR_INVALID);
    assert(t01_guest_drop(host, &guest, h_app | 0xFFFFu) == CART_ERR_NOT_FOUND);

    /* A stale APP ID whose slot now holds a SYSTEM object is stale, not denied.
     * The host-side release still accepts SYSTEM handles. */
    const cart_handle_t h_sys2 = cart_handle_create(host, type, CART_SCOPE_SYSTEM, &sys2, t01_unlocked_dtor, NULL);
    assert((h_sys2 & 0xFFFFu) == (h_app & 0xFFFFu) && h_sys2 != h_app);
    assert(t01_guest_drop(host, &guest, h_app) == CART_ERR_NOT_FOUND);
    assert(sys2.dtor_calls == 0u);
    assert(cart_handle_release(host, h_sys2) == CART_OK);
    assert(sys2.dtor_calls == 1u);
    assert(t01_guest_drop(host, &guest, h_sys2) == CART_ERR_NOT_FOUND);

    assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(g_runner.loaded_image == g_img_b);
    assert(sys.dtor_calls == 0u);
    assert(t01_guest_drop(host, &guest, h_sys) == CART_ERR_DENIED);
    assert(cart_handle_get(host, h_sys, type) == &sys);

    cart_host_shutdown(host);
    assert(sys.dtor_calls == 0u);
    assert(cart_host_destroy(host) == CART_OK);
    assert(sys.dtor_calls == 1u && app.dtor_calls == 1u && sys2.dtor_calls == 1u);
    env_destroy(&g_env);
}

/* =========================================================================
 * T02: R1-P1-1 Stale Async Resource + Ready-Reap + Full Handle Table + R2-3
 * ========================================================================= */
typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    bool            worker_pinned;
    bool            release_worker;
    uint32_t        doc_refs;
    uint32_t        doc_dtor_calls;
    uint32_t        surface_dtor_calls;
    uint32_t        last_req_id;
    uint32_t        last_app_gen;
    uint8_t         copied_req[16];
    size_t          copied_len;
    bool            fail_sync_enqueue;
    bool            cancel_same_gen;
    cart_host_t    *host;
    cart_handle_t   doc_handle;
    cart_err_t      complete_rc;
} t02_svc_t;

static void t02_doc_drop(t02_svc_t *s)
{
    pthread_mutex_lock(&s->mu);
    assert(s->doc_refs > 0u);
    const bool zero = (--s->doc_refs == 0u);
    if (zero) ++s->doc_dtor_calls;
    pthread_mutex_unlock(&s->mu);
}

static void t02_doc_handle_dtor(void *ptr, void *ctx)
{
    (void)ptr;
    t02_doc_drop((t02_svc_t *)ctx);
}

static void t02_surface_dtor(void *ptr, void *ctx)
{
    (void)ptr;
    t02_svc_t *s = (t02_svc_t *)ctx;
    pthread_mutex_lock(&s->mu);
    ++s->surface_dtor_calls;
    pthread_mutex_unlock(&s->mu);
}

static void *t02_worker_fn(void *arg)
{
    t02_svc_t *s = (t02_svc_t *)arg;
    pthread_mutex_lock(&s->mu);
    s->worker_pinned = true;
    pthread_cond_broadcast(&s->cv);
    while (!s->release_worker) {
        pthread_cond_wait(&s->cv, &s->mu);
    }
    /* Verify request copy survived caller buffer overwrite! */
    assert(s->copied_len == 4u && memcmp(s->copied_req, "PAGE", 4u) == 0);
    const uint32_t gen = s->last_app_gen;
    const uint32_t req = s->last_req_id;
    const bool cancelled = s->cancel_same_gen;
    pthread_mutex_unlock(&s->mu);

    static uint8_t dummy_surf = 0xAA;
    const cart_async_resource_t res = {
        .type_id  = CART_TYPE_SURFACE,
        .ptr      = &dummy_surf,
        .dtor     = t02_surface_dtor,
        .dtor_ctx = s
    };
    if (cancelled) {
        s->complete_rc = cart_complete_async(s->host, gen, req, CART_ERR_STALE, NULL, 0u, &res);
    } else {
        s->complete_rc = cart_complete_async(s->host, gen, req, CART_OK, NULL, 0u, &res);
    }
    t02_doc_drop(s);
    return NULL;
}

static cart_err_t t02_call_async(void *ctx, cart_host_t *host, cart_mem_account_t account,
                                 uint32_t req_id, uint16_t op, const uint8_t *req, size_t req_len)
{
    (void)op;
    t02_svc_t *s = (t02_svc_t *)ctx;
    if (s->fail_sync_enqueue) return CART_ERR_NOMEM;
    assert(req_len <= sizeof(s->copied_req));
    /* Validate & retain input on main thread BEFORE enqueueing! */
    void *doc = cart_handle_get(host, s->doc_handle, CART_TYPE_USER + 10u);
    if (!doc) return CART_ERR_NOT_FOUND;

    pthread_mutex_lock(&s->mu);
    ++s->doc_refs;
    s->last_app_gen = account.app_gen;
    s->last_req_id = req_id;
    memcpy(s->copied_req, req, req_len);
    s->copied_len = req_len;
    pthread_mutex_unlock(&s->mu);
    return CART_OK;
}

typedef struct {
    uint16_t    svc_id;
    uint32_t    req_id;
    bool        start_job;
    bool        drop_doc;
    cart_handle_t doc_handle;
    cart_err_t  last_start_err;
    cart_event_t last_done;
    uint32_t    done_count;
} t02_guest_t;

static cart_step_status_t t02_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                   const cart_guest_ops_t *ops, const cart_event_t *ev,
                                   uint32_t insn, uint64_t dl)
{
    (void)r; (void)insn; (void)dl;
    t02_guest_t *g = (t02_guest_t *)ctx;
    if (ev && ev->type == CART_EV_UI && g->start_job) {
        g->start_job = false;
        uint8_t req_buf[4] = {'P', 'A', 'G', 'E'};
        g->last_start_err = ops->svc_start(host, g->svc_id, 1u, req_buf, sizeof(req_buf), &g->req_id);
        memset(req_buf, 0xFF, sizeof(req_buf)); /* overwrite caller buffer immediately! */
    } else if (ev && ev->type == CART_EV_UI && g->drop_doc) {
        g->drop_doc = false;
        assert(ops->handle_drop(host, g->doc_handle) == CART_OK);
    } else if (ev && ev->type == CART_EV_ASYNC_DONE) {
        g->last_done = *ev;
        ++g->done_count;
    }
    return CART_STEP_WAITING;
}

static void test_t02_stale_async_and_worker_input(void)
{
    env_init(&g_env);
    static t02_guest_t guest;
    memset(&guest, 0, sizeof(guest));
    mock_runner_init(&g_runner, t02_step, &guest);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
    mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    static t02_svc_t svc_state;
    memset(&svc_state, 0, sizeof(svc_state));
    assert(pthread_mutex_init(&svc_state.mu, NULL) == 0);
    assert(pthread_cond_init(&svc_state.cv, NULL) == 0);

    static cart_service_t svc;
    svc = (cart_service_t){
        .name       = "reader",
        .version    = 1u,
        .ctx        = &svc_state,
        .memory     = {.max_app_bytes = UINT32_MAX},
        .call_async = t02_call_async
    };

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.handle_table_cap = 2u;
    g_cfg.async_table_cap = 1u; /* any leaked completion slot fails the next svc_start */
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    svc_state.host = host;
    assert(cart_register_service(host, &svc, &guest.svc_id) == CART_OK);

    /* Boot appA */
    assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    const uint32_t gen_a = cart_host_app_gen(host);

    /* Create doc handle for appA */
    static int dummy_doc = 42;
    svc_state.doc_refs = 1u;
    svc_state.doc_handle = cart_handle_create(host, CART_TYPE_USER + 10u, CART_SCOPE_APP,
                                              &dummy_doc, t02_doc_handle_dtor, &svc_state);
    guest.doc_handle = svc_state.doc_handle;
    assert(svc_state.doc_handle != CART_HANDLE_INVALID);

    /* Sync enqueue failure rolls back reserved async slot */
    svc_state.fail_sync_enqueue = true;
    guest.start_job = true;
    assert(post_ev(host, CART_EV_UI, 0u, gen_a, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u);
    assert(guest.last_start_err == CART_ERR_NOMEM);
    svc_state.fail_sync_enqueue = false;

    /* R2-3a: Same-gen doc close while worker paused holding doc */
    guest.start_job = true;
    assert(post_ev(host, CART_EV_UI, 0u, gen_a, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u);
    assert(guest.last_start_err == CART_OK);

    pthread_t th;
    assert(pthread_create(&th, NULL, t02_worker_fn, &svc_state) == 0);
    pthread_mutex_lock(&svc_state.mu);
    while (!svc_state.worker_pinned) pthread_cond_wait(&svc_state.cv, &svc_state.mu);
    pthread_mutex_unlock(&svc_state.mu);

    /* Drop doc handle on main thread: ID immediately invalid, doc NOT yet freed! */
    guest.drop_doc = true;
    assert(post_ev(host, CART_EV_UI, 0u, gen_a, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u);
    assert(cart_handle_get(host, svc_state.doc_handle, CART_TYPE_USER + 10u) == NULL);
    assert(svc_state.doc_dtor_calls == 0u);

    /* Release worker with same-gen cancellation -> delivers CART_ERR_STALE once, frees surface & doc once */
    pthread_mutex_lock(&svc_state.mu);
    svc_state.cancel_same_gen = true;
    svc_state.release_worker = true;
    pthread_cond_broadcast(&svc_state.cv);
    pthread_mutex_unlock(&svc_state.mu);
    assert(pthread_join(th, NULL) == 0);
    assert(svc_state.doc_dtor_calls == 1u);
    assert(svc_state.surface_dtor_calls == 1u);

    pump_until_running(host, 8u);
    assert(guest.done_count == 1u);
    assert(guest.last_done.arg1 == CART_ERR_STALE && guest.last_done.handle == CART_HANDLE_INVALID);

    /* R1-P1-1 + R2-3b: Switch appA -> appB while worker holds doc & completes late */
    svc_state.doc_refs = 1u;
    svc_state.doc_dtor_calls = 0u;
    svc_state.surface_dtor_calls = 0u;
    svc_state.worker_pinned = false;
    svc_state.release_worker = false;
    svc_state.cancel_same_gen = false;
    svc_state.doc_handle = cart_handle_create(host, CART_TYPE_USER + 10u, CART_SCOPE_APP,
                                              &dummy_doc, t02_doc_handle_dtor, &svc_state);
    guest.start_job = true;
    assert(post_ev(host, CART_EV_UI, 0u, gen_a, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u);
    assert(guest.last_start_err == CART_OK);

    assert(pthread_create(&th, NULL, t02_worker_fn, &svc_state) == 0);
    pthread_mutex_lock(&svc_state.mu);
    while (!svc_state.worker_pinned) pthread_cond_wait(&svc_state.cv, &svc_state.mu);
    pthread_mutex_unlock(&svc_state.mu);

    /* Switch to appB BEFORE worker finishes */
    guest.done_count = 0u;
    assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(cart_host_app_gen(host) == gen_a + 1u);
    assert(svc_state.doc_dtor_calls == 0u); /* worker still holds ref */

    /* Now unblock worker -> stale complete drops surface once, drops doc ref -> doc freed once */
    pthread_mutex_lock(&svc_state.mu);
    svc_state.release_worker = true;
    pthread_cond_broadcast(&svc_state.cv);
    pthread_mutex_unlock(&svc_state.mu);
    assert(pthread_join(th, NULL) == 0);
    assert(svc_state.complete_rc == CART_ERR_STALE);
    assert(svc_state.doc_dtor_calls == 1u);
    assert(svc_state.surface_dtor_calls == 1u);

    pump_until_running(host, 8u);
    assert(guest.done_count == 0u); /* B never received A's completion */

    /* R1-P1-1 path 2: READY slot reaped on switch before delivery */
    const uint32_t gen_b = cart_host_app_gen(host);
    svc_state.doc_refs = 1u;
    svc_state.surface_dtor_calls = 0u;
    svc_state.doc_handle = cart_handle_create(host, CART_TYPE_USER + 10u, CART_SCOPE_APP,
                                              &dummy_doc, t02_doc_handle_dtor, &svc_state);
    guest.start_job = true;
    assert(post_ev(host, CART_EV_UI, 0u, gen_b, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u);
    t02_doc_drop(&svc_state); /* simulate worker finishing doc read */
    static uint8_t surf2 = 0xBB;
    const cart_async_resource_t res2 = {CART_TYPE_SURFACE, &surf2, t02_surface_dtor, &svc_state};
    assert(cart_complete_async(host, gen_b, guest.req_id, CART_OK, NULL, 0u, &res2) == CART_OK);
    assert(svc_state.surface_dtor_calls == 0u);
    /* Switch before popping READY slot! */
    assert(cart_host_request_switch(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(svc_state.surface_dtor_calls == 1u);
    assert(guest.done_count == 0u);

    /* R1-P1-1 path 3: Handle Table full at delivery time -> dtor once + CART_ERR_NOMEM */
    const uint32_t gen_h = cart_host_app_gen(host);
    svc_state.doc_refs = 1u;
    svc_state.surface_dtor_calls = 0u;
    svc_state.doc_handle = cart_handle_create(host, CART_TYPE_USER + 10u, CART_SCOPE_APP,
                                              &dummy_doc, t02_doc_handle_dtor, &svc_state);
    /* Fill second (last) handle slot */
    static int dummy_extra = 99;
    const cart_handle_t h_fill = cart_handle_create(host, CART_TYPE_USER + 11u, CART_SCOPE_APP,
                                                    &dummy_extra, NULL, NULL);
    assert(h_fill != CART_HANDLE_INVALID);
    guest.start_job = true;
    assert(post_ev(host, CART_EV_UI, 0u, gen_h, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u);
    t02_doc_drop(&svc_state);
    assert(cart_complete_async(host, gen_h, guest.req_id, CART_OK, NULL, 0u, &res2) == CART_OK);
    pump_until_running(host, 8u);
    assert(svc_state.surface_dtor_calls == 1u);
    assert(guest.done_count == 1u && guest.last_done.arg1 == CART_ERR_NOMEM);
    assert(guest.last_done.handle == CART_HANDLE_INVALID);

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    assert(pthread_mutex_destroy(&svc_state.mu) == 0);
    assert(pthread_cond_destroy(&svc_state.cv) == 0);
    env_destroy(&g_env);
}

/* =========================================================================
 * T03: R1-P1-2 START Before Retained System Event (Queue Cap = 1)
 * ========================================================================= */
static cart_step_status_t t03_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                   const cart_guest_ops_t *ops, const cart_event_t *ev,
                                   uint32_t insn, uint64_t dl)
{
    (void)host; (void)ops; (void)insn; (void)dl;
    bool *slice_b_start = (bool *)ctx;
    if (r->loaded_image == g_img_b && ev && ev->type == CART_EV_APP_START && *slice_b_start) {
        *slice_b_start = false;
        return CART_STEP_BUDGET_HIT;
    }
    return CART_STEP_WAITING;
}

static void test_t03_start_before_system_event(void)
{
    env_init(&g_env);
    bool slice_b_start = true;
    mock_runner_init(&g_runner, t03_step, &slice_b_start);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
    mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.home_app_id = "fallback";
    g_cfg.event_queue_cap = 1u;
    g_cfg.pause_budget_insns = 0u;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);

    assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    mock_runner_clear_log(&g_runner);

    /* Fill the 1-slot FIFO with a retained system audio notification */
    assert(post_ev(host, CART_EV_SERVICE, 3u, CART_APP_GEN_SYSTEM, 0u, 777u, 0) == CART_OK);
    assert(post_ev(host, CART_EV_SERVICE, 3u, CART_APP_GEN_SYSTEM, 0u, 777u, 0) == CART_ERR_OVERFLOW);

    /* Request switch to appB while FIFO is 100% full */
    assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);

    /* Pump 1: inspect -> pending, enter load */
    cart_pump_result_t r = cart_host_pump(host, 50000u, 4000u);
    assert(r.needs_more);
    /* Pump 2: load body -> runner.load -> STARTING */
    r = cart_host_pump(host, 50000u, 4000u);
    assert(r.needs_more);
    /* Pump 3: B receives START -> BUDGET_HIT */
    r = cart_host_pump(host, 50000u, 4000u);
    assert(r.did_work && r.needs_more);
    /* Pump 4: B receives NULL resume -> WAITING (retained sys event still waiting -> needs_more!) */
    r = cart_host_pump(host, 50000u, 4000u);
    assert(r.did_work && r.needs_more);
    /* Pump 5: B receives retained system audio event -> queue empty */
    r = cart_host_pump(host, 50000u, 4000u);
    assert(r.did_work && !r.needs_more);

    assert(g_runner.log_count == 3u);
    assert(!g_runner.log[0].is_resume && g_runner.log[0].ev.type == CART_EV_APP_START);
    assert(g_runner.log[1].is_resume);
    assert(!g_runner.log[2].is_resume && g_runner.log[2].ev.type == CART_EV_SERVICE &&
           g_runner.log[2].ev.arg0 == 777u);

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);
}

/* R3-5: only ordinary types enter the general queue (T03 + T06 invariants). */
static void t03_assert_rejected(cart_host_t *host, uint16_t type, uint32_t target_gen,
                                uint32_t coalesce_key)
{
    static cart_event_t before[2];
    assert(host->event_cap == 2u);
    memcpy(before, host->events, sizeof(before));
    const uint32_t head = host->event_head, count = host->event_count, peak = host->event_peak;
    const uint32_t wakes = g_env.wake_calls, logged = g_runner.log_count;

    assert(post_ev(host, type, 1u, target_gen, coalesce_key, 999u, 0) == CART_ERR_INVALID);

    assert(memcmp(before, host->events, sizeof(before)) == 0);
    assert(host->event_head == head && host->event_count == count && host->event_peak == peak);
    assert(g_env.wake_calls == wakes && g_runner.log_count == logged);
}

static void test_t03_t06_post_accepts_ordinary_only(void)
{
    static const uint16_t rejected[] = {
        CART_EV_APP_START, CART_EV_APP_PAUSE, CART_EV_ASYNC_DONE, CART_EV_LAUNCH_FAILED,
        0u, CART_EV_LAUNCH_FAILED + 1u, UINT16_MAX /* none, first undefined, field maximum */
    };
    static const uint16_t ordinary[] = {
        CART_EV_UI, CART_EV_SERVICE, CART_EV_KEY, CART_EV_TIMER
    };
    env_init(&g_env);
    mock_runner_init(&g_runner, NULL, NULL);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.event_queue_cap = 2u;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_host_request_switch(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    const uint32_t gen = cart_host_app_gen(host);
    mock_runner_clear_log(&g_runner);

    /* Empty, partly filled and full FIFO: rejected before coalescing, stale and capacity checks */
    for (uint32_t queued = 0u; queued <= 2u; ++queued) {
        if (queued > 0u) assert(post_ev(host, CART_EV_KEY, 1u, gen, queued, queued, 0) == CART_OK);
        for (size_t i = 0; i < sizeof(rejected) / sizeof(rejected[0]); ++i) {
            t03_assert_rejected(host, rejected[i], gen, 0u);
            t03_assert_rejected(host, rejected[i], gen, 1u);
            t03_assert_rejected(host, rejected[i], gen + 99u, 0u);
            t03_assert_rejected(host, rejected[i], CART_APP_GEN_SYSTEM, 0u);
        }
    }
    pump_until_running(host, 8u);
    assert(g_runner.log_count == 2u);
    for (uint32_t i = 0; i < 2u; ++i) {
        assert(g_runner.log[i].ev.type == CART_EV_KEY && g_runner.log[i].ev.arg0 == i + 1u);
    }

    mock_runner_clear_log(&g_runner);
    for (uint32_t i = 0; i < sizeof(ordinary) / sizeof(ordinary[0]); ++i) {
        const uint32_t wakes = g_env.wake_calls;
        assert(post_ev(host, ordinary[i], 1u, gen, 0u, i, 0) == CART_OK);
        assert(g_env.wake_calls == wakes + 1u);
        pump_until_running(host, 8u);
        assert(g_runner.log_count == i + 1u);
        assert(g_runner.log[i].ev.type == ordinary[i] && g_runner.log[i].ev.arg0 == i);
    }

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);
}

/* =========================================================================
 * T04: R1-P1-3 + R2-2 Deadlines, Slow Load, Last-Slice Expiry & 32-bit Wrap
 * ========================================================================= */
typedef struct {
    test_env_t        *env;
    uint64_t           consume_us;
    cart_step_status_t ret;
    bool               hang_app_a;
    uint64_t           max_step_us;
} t04_ctx_t;

static cart_step_status_t t04_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                   const cart_guest_ops_t *ops, const cart_event_t *ev,
                                   uint32_t insn, uint64_t dl)
{
    (void)host; (void)ops; (void)insn;
    t04_ctx_t *c = (t04_ctx_t *)ctx;
    if (r->loaded_image == g_img_fb) return CART_STEP_WAITING;
    if (ev && ev->type == CART_EV_APP_START) return CART_STEP_WAITING;

    const uint64_t start = env_now_us(c->env);
    if (c->hang_app_a) {
        assert(dl > start);
        const uint64_t step_len = dl - start;
        if (step_len > c->max_step_us) c->max_step_us = step_len;
        env_advance_us(c->env, step_len);
        return CART_STEP_BUDGET_HIT;
    }
    env_advance_us(c->env, c->consume_us);
    return c->ret;
}

static cart_host_t *t04_boot_for_boundary(void)
{
    env_init(&g_env);
    mock_runner_init(&g_runner, NULL, NULL);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.event_exec_timeout_ms = 0u; /* leaves the event wall as the only step deadline */
    g_cfg.event_queue_cap = 1u;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_host_request_switch(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    mock_runner_clear_log(&g_runner);
    return host;
}

static void t04_teardown(cart_host_t *host)
{
    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);
}

/* R3-1: the pump deadline passes after the dispatch check, before the step.
 * R5: both the pre-dequeue and post-dequeue clock scripts must keep the event queued. */
static void t04_key_across_pump_deadline(void)
{
    for (uint32_t after = 0u; after <= 1u; ++after) {
        for (uint32_t limit = 4000u; limit <= 4001u; ++limit) {
            cart_host_t *host = t04_boot_for_boundary();
            const uint32_t gen = cart_host_app_gen(host);
            assert(post_ev(host, CART_EV_KEY, 0u, gen, 7u, 1u, 0) == CART_OK);

            cart_pump_result_t r = pump_t04_deadline(host, &g_env, limit, after != 0u);
            if (limit == 4000u) {
                assert(!r.did_work && r.needs_more && g_runner.log_count == 0u);
                /* Undelivered means still queued: it coalesces and occupies the only slot. */
                assert(post_ev(host, CART_EV_KEY, 0u, gen, 7u, 2u, 0) == CART_OK);
                assert(post_ev(host, CART_EV_KEY, 0u, gen, 0u, 3u, 0) == CART_ERR_OVERFLOW);

                /* Waiting longer than the event wall must not count against the event. */
                env_advance_us(&g_env, 400000u);
                const uint64_t dispatch_us = env_now_us(&g_env);
                r = cart_host_pump(host, 50000u, 0u);
                assert(r.did_work && g_runner.log[0].deadline_us == dispatch_us + 300000u);
            }
            assert(!r.needs_more);
            for (int i = 0; i < 3; ++i) cart_host_pump(host, 50000u, 4000u);
            assert(g_runner.log_count == 1u && !g_runner.log[0].is_resume);
            assert(g_runner.log[0].ev.type == CART_EV_KEY);
            assert(g_runner.log[0].ev.arg0 == ((limit == 4000u) ? 2u : 1u));
            assert(cart_host_app_gen(host) == gen);
            t04_teardown(host);
        }
    }
}

static void t04_undelivered_then_switch_or_shutdown(void)
{
    /* 0 = app event, 1 = retained system event, 2 = shutdown */
    for (uint32_t after = 0u; after <= 1u; ++after) {
        for (int sc = 0; sc < 3; ++sc) {
            cart_host_t *host = t04_boot_for_boundary();
            const uint32_t gen = cart_host_app_gen(host);
            const uint32_t target = (sc == 1) ? CART_APP_GEN_SYSTEM : gen;
            assert(post_ev(host, CART_EV_SERVICE, 1u, target, 0u, 777u, 0) == CART_OK);
            assert(pump_t04_deadline(host, &g_env, 4000u, after != 0u).needs_more);
            assert(g_runner.log_count == 0u);

            if (sc == 2) {
                cart_host_shutdown(host);
                const cart_pump_result_t r = cart_host_pump(host, 50000u, 4000u);
                assert(r.stop_reason == CART_STOP_SHUTDOWN && !r.needs_more);
                assert(g_runner.log_count == 0u);
            } else {
                assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);
                pump_until_running(host, 16u);
                assert(g_runner.loaded_image == g_img_b);
                assert(g_runner.log[0].ev.type == CART_EV_APP_PAUSE);
                assert(g_runner.log[1].ev.type == CART_EV_APP_START);
                assert(g_runner.log_count == ((sc == 1) ? 3u : 2u));
                if (sc == 1) {
                    assert(!g_runner.log[2].is_resume && g_runner.log[2].ev.type == CART_EV_SERVICE);
                    assert(g_runner.log[2].ev.arg0 == 777u);
                }
            }
            t04_teardown(host);
        }
    }
}

/* R5-P1: a system notification deferred after the dequeue point survives a switch. */
static void t04_r5_system_event_across_switch(uint32_t target_is_system)
{
    cart_host_t *host = t04_boot_for_boundary();
    const uint32_t gen = cart_host_app_gen(host);
    const uint32_t target = target_is_system ? CART_APP_GEN_SYSTEM : gen;
    assert(post_ev(host, CART_EV_SERVICE, 3u, target, 0u, 777u, 0) == CART_OK);
    const cart_pump_result_t expired = pump_after_dequeue_deadline(host, &g_env, 4000u);
    assert(!expired.did_work && expired.needs_more && g_runner.log_count == 0u);

    assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(g_runner.loaded_image == g_img_b);
    assert(g_runner.log[0].ev.type == CART_EV_APP_PAUSE);
    assert(g_runner.log[1].ev.type == CART_EV_APP_START);
    if (target_is_system) {
        assert(g_runner.log_count == 3u);
        assert(!g_runner.log[2].is_resume && g_runner.log[2].ev.type == CART_EV_SERVICE);
        assert(g_runner.log[2].ev.arg0 == 777u);
    } else {
        assert(g_runner.log_count == 2u);
    }
    t04_teardown(host);
}

/* R5-P2: a deferred FIFO head still coalesces and still occupies capacity. */
static void t04_r5_deferred_fifo_coalesce(bool same_key)
{
    cart_host_t *host = t04_boot_for_boundary();
    const uint32_t gen = cart_host_app_gen(host);
    assert(post_ev(host, CART_EV_KEY, 0u, gen, 7u, 1u, 0) == CART_OK);
    const cart_pump_result_t expired = pump_after_dequeue_deadline(host, &g_env, 4000u);
    assert(!expired.did_work && expired.needs_more && g_runner.log_count == 0u);

    if (same_key) {
        assert(post_ev(host, CART_EV_KEY, 0u, gen, 7u, 2u, 0) == CART_OK);
    } else {
        assert(post_ev(host, CART_EV_KEY, 0u, gen, 8u, 2u, 0) == CART_ERR_OVERFLOW);
    }
    pump_until_running(host, 8u);
    assert(g_runner.log_count == 1u && g_runner.log[0].ev.type == CART_EV_KEY);
    assert(g_runner.log[0].ev.arg0 == (same_key ? 2u : 1u));
    t04_teardown(host);
}

/* HAL lock wait of 2 us at 3,999 us must match the post-dequeue clock script. */
static cart_pump_result_t pump_with_lock_wait(cart_host_t *host, test_env_t *e)
{
    static const uint32_t reads[] = {0u, 3998u, 3999u};
    pthread_mutex_lock(&e->alloc_mu);
    e->lock_wait_us = 2u;
    e->lock_wait_after_us = e->now_us + 3999u;
    pthread_mutex_unlock(&e->alloc_mu);
    const cart_pump_result_t r = pump_with_clock_reads(host, e, 4000u, reads, 3u);
    pthread_mutex_lock(&e->alloc_mu);
    e->lock_wait_us = 0u;
    e->lock_wait_after_us = 0u;
    pthread_mutex_unlock(&e->alloc_mu);
    return r;
}

static void t04_r5_lock_wait_matches_script(bool switch_after)
{
    cart_host_t *host = t04_boot_for_boundary();
    const uint32_t gen = cart_host_app_gen(host);
    if (switch_after) {
        assert(post_ev(host, CART_EV_SERVICE, 3u, CART_APP_GEN_SYSTEM, 0u, 777u, 0) == CART_OK);
    } else {
        assert(post_ev(host, CART_EV_KEY, 0u, gen, 7u, 1u, 0) == CART_OK);
    }
    const cart_pump_result_t expired = pump_with_lock_wait(host, &g_env);
    assert(!expired.did_work && expired.needs_more && g_runner.log_count == 0u);

    if (switch_after) {
        assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);
        pump_until_running(host, 16u);
        assert(g_runner.log_count == 3u);
        assert(g_runner.log[2].ev.type == CART_EV_SERVICE && g_runner.log[2].ev.arg0 == 777u);
    } else {
        assert(post_ev(host, CART_EV_KEY, 0u, gen, 7u, 2u, 0) == CART_OK);
        assert(post_ev(host, CART_EV_KEY, 0u, gen, 8u, 3u, 0) == CART_ERR_OVERFLOW);
        pump_until_running(host, 8u);
        assert(g_runner.log_count == 1u && g_runner.log[0].ev.arg0 == 2u);
    }
    t04_teardown(host);
}

/* After ready_at passes, the commit lock wait must not start a new slice. */
static void t04_commit_lock_wait_crosses_deadline(void)
{
    static const uint32_t reads[] = {0u, 3998u, 3999u, 3999u};
    cart_host_t *host = t04_boot_for_boundary();
    const uint32_t gen = cart_host_app_gen(host);
    assert(post_ev(host, CART_EV_KEY, 0u, gen, 7u, 1u, 0) == CART_OK);

    pthread_mutex_lock(&g_env.alloc_mu);
    g_env.lock_wait_us = 2u;
    g_env.lock_wait_after_us = 0u;
    g_env.lock_wait_on_nth = 3u; /* query, peek, then FIFO commit */
    pthread_mutex_unlock(&g_env.alloc_mu);

    const cart_pump_result_t r = pump_with_clock_reads(host, &g_env, 4000u, reads, 4u);
    pthread_mutex_lock(&g_env.alloc_mu);
    g_env.lock_wait_us = 0u;
    g_env.lock_wait_on_nth = 0u;
    pthread_mutex_unlock(&g_env.alloc_mu);

    assert(!r.did_work && r.needs_more && g_runner.log_count == 0u);
    assert(post_ev(host, CART_EV_KEY, 0u, gen, 7u, 2u, 0) == CART_OK);
    assert(post_ev(host, CART_EV_KEY, 0u, gen, 8u, 3u, 0) == CART_ERR_OVERFLOW);
    pump_until_running(host, 8u);
    assert(g_runner.log_count == 1u && g_runner.log[0].ev.arg0 == 2u);
    t04_teardown(host);
}

static void test_t04_deadline_slow_load_and_r2_2(void)
{
    env_init(&g_env);
    /* Start past 32-bit microsecond boundary (> 4294967295 us) to verify 64-bit math. */
    g_env.now_us = 5000000000ULL;

    t04_ctx_t ctx = {.env = &g_env, .hang_app_a = true};
    mock_runner_init(&g_runner, t04_step, &ctx);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_app_entry_t *app_a = mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), false);
    app_a->body_delay_us = 50000u; /* 50 ms slow SD load */
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    cfg_only_runner(&g_cfg, &g_runner, CART_ARCH_RV32IM);
    loader_use_rv32im(&g_loader);
    g_cfg.event_wall_timeout_ms = 300u;
    g_cfg.event_exec_timeout_ms = 0u; /* isolate wall clock */
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);

    /* Slow async load of appA: never blocks pump, waiting_load == true while pending */
    assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
    assert(cart_host_pump(host, 50000u, 4000u).needs_more);
    cart_pump_result_t pr = cart_host_pump(host, 50000u, 4000u);
    assert(!pr.needs_more && pr.waiting_load);
    env_advance_us(&g_env, 16000u);
    pr = cart_host_pump(host, 50000u, 4000u);
    assert(!pr.needs_more && pr.waiting_load);
    env_advance_us(&g_env, 34000u);
    pump_until_running(host, 16u);
    assert(g_runner.loaded_image == g_img_a);

    /* Infinite-loop event at 16 ms schedule, 4 ms pump slice -> < 500 ms recovery to Flash fallback */
    const uint64_t ev_t0 = env_now_us(&g_env);
    assert(post_ev(host, CART_EV_KEY, 0u, cart_host_app_gen(host), 0u, 0u, 0) == CART_OK);

    bool recovered = false;
    for (unsigned i = 0; i < 40u; ++i) {
        cart_host_pump(host, 50000u, 4000u);
        if (g_runner.loaded_image == g_img_fb) {
            pump_until_running(host, 8u);
            recovered = true;
            break;
        }
        env_advance_us(&g_env, 16000u);
    }
    assert(recovered);
    assert(ctx.max_step_us <= 4000u);
    const uint64_t recovery_us = env_now_us(&g_env) - ev_t0;
    assert(recovery_us >= 300000u && recovery_us < 500000u);

    /* R2-2 case A & B: 299 ms -> 301 ms returning WAITING or EXITED MUST both fault to fallback */
    for (int mode = 0; mode < 2; ++mode) {
        ctx.hang_app_a = false;
        app_a->body_delay_us = 0u;
        assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
        pump_until_running(host, 16u);
        assert(g_runner.loaded_image == g_img_a);

        assert(post_ev(host, CART_EV_KEY, 0u, cart_host_app_gen(host), 0u, 0u, 0) == CART_OK);
        ctx.consume_us = 1000u;
        ctx.ret = CART_STEP_BUDGET_HIT;
        cart_host_pump(host, 50000u, 4000u); /* t = +1 ms */
        env_advance_us(&g_env, 298000u);     /* t = +299 ms */
        ctx.consume_us = 2000u;              /* returns at +301 ms */
        ctx.ret = (mode == 0) ? CART_STEP_WAITING : CART_STEP_EXITED;
        cart_host_pump(host, 50000u, 4000u);
        pump_until_running(host, 16u);
        assert(g_runner.loaded_image == g_img_fb); /* faulted -> fallback, NOT home! */
    }

    /* R2-2 case C: yield at 288 ms, rescheduled at 304 ms -> MUST NOT call step again! */
    assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(post_ev(host, CART_EV_KEY, 0u, cart_host_app_gen(host), 0u, 0u, 0) == CART_OK);
    ctx.consume_us = 1000u;
    ctx.ret = CART_STEP_BUDGET_HIT;
    cart_host_pump(host, 50000u, 4000u);
    env_advance_us(&g_env, 287000u);
    cart_host_pump(host, 50000u, 4000u); /* ~289 ms */
    const uint32_t steps_before = g_runner.step_calls;
    env_advance_us(&g_env, 16000u); /* 305 ms > 300 ms */
    cart_host_pump(host, 50000u, 4000u);
    assert(g_runner.step_calls == steps_before); /* did NOT call runner.step after expiry! */
    pump_until_running(host, 16u);
    assert(g_runner.loaded_image == g_img_fb);

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);

    /* R2-2 case D: Cumulative exec timeout = 100 ms with wall timeout disabled */
    g_cfg.event_wall_timeout_ms = 0u;
    g_cfg.event_exec_timeout_ms = 100u;
    host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(post_ev(host, CART_EV_KEY, 0u, cart_host_app_gen(host), 0u, 0u, 0) == CART_OK);
    ctx.consume_us = 50000u;
    ctx.ret = CART_STEP_BUDGET_HIT;
    cart_host_pump(host, 50000u, 0u); /* 50 ms exec */
    env_advance_us(&g_env, 500000u);  /* wall time huge, exec still 50 ms */
    ctx.consume_us = 50000u;
    ctx.ret = CART_STEP_WAITING;      /* hits exactly 100 ms exec -> fault! */
    cart_host_pump(host, 50000u, 0u);
    pump_until_running(host, 16u);
    assert(g_runner.loaded_image == g_img_fb);

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);

    t04_key_across_pump_deadline();
    t04_undelivered_then_switch_or_shutdown();
    t04_r5_system_event_across_switch(1u);
    t04_r5_system_event_across_switch(0u);
    t04_r5_deferred_fifo_coalesce(true);
    t04_r5_deferred_fifo_coalesce(false);
    t04_r5_lock_wait_matches_script(true);
    t04_r5_lock_wait_matches_script(false);
    t04_commit_lock_wait_crosses_deadline();
}

/* =========================================================================
 * T05: R1-P2-1 Multi-Service Coalescing Isolation & Cross-Thread Gen Filter
 * ========================================================================= */
static void test_t05_multi_service_coalesce(void)
{
    env_init(&g_env);
    mock_runner_init(&g_runner, NULL, NULL);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_host_request_switch(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    const uint32_t gen = cart_host_app_gen(host);
    mock_runner_clear_log(&g_runner);

    /* Coalesce key = 1 across audio (svc 1) and sensor (svc 2) */
    assert(post_ev(host, CART_EV_SERVICE, 1u, gen, 1u, 0u, 10) == CART_OK);
    assert(post_ev(host, CART_EV_SERVICE, 2u, gen, 1u, 0u, 20) == CART_OK);
    assert(post_ev(host, CART_EV_SERVICE, 1u, gen, 1u, 0u, 30) == CART_OK);
    pump_until_running(host, 16u);
    assert(g_runner.log_count == 2u);
    assert(g_runner.log[0].ev.source_svc_id == 1u && g_runner.log[0].ev.arg1 == 30);
    assert(g_runner.log[1].ev.source_svc_id == 2u && g_runner.log[1].ev.arg1 == 20);

    /* Coalesce key = 0 -> strict FIFO preserves all 3 */
    mock_runner_clear_log(&g_runner);
    assert(post_ev(host, CART_EV_SERVICE, 1u, gen, 0u, 0u, 10) == CART_OK);
    assert(post_ev(host, CART_EV_SERVICE, 2u, gen, 0u, 0u, 20) == CART_OK);
    assert(post_ev(host, CART_EV_SERVICE, 1u, gen, 0u, 0u, 30) == CART_OK);
    pump_until_running(host, 16u);
    assert(g_runner.log_count == 3u);
    assert(g_runner.log[0].ev.arg1 == 10 && g_runner.log[1].ev.arg1 == 20 && g_runner.log[2].ev.arg1 == 30);

    /* Stale app_gen rejected */
    assert(post_ev(host, CART_EV_SERVICE, 1u, gen + 99u, 0u, 0u, 0) == CART_ERR_STALE);

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);
}

/* =========================================================================
 * T06: R1-P2-2 Full FIFO Async Delivery + R2-6 Fairness & Cursor Rotation
 * ========================================================================= */
typedef struct {
    uint16_t svc_id;
    uint32_t last_req_id;
    uint32_t completed_reqs[256];
    uint32_t completed_count;
    bool     requeue_on_done;
    bool     slice_once;
    uint32_t fifo_seen;
    uint32_t ready_seen;
    uint32_t seq[128]; /* 1 = FIFO, 2 = READY */
    uint32_t seq_count;
} t06_ctx_t;

static cart_err_t t06_noop_async(void *ctx, cart_host_t *host, cart_mem_account_t account,
                                 uint32_t req_id, uint16_t op, const uint8_t *req, size_t req_len)
{
    (void)ctx; (void)host; (void)account; (void)req_id; (void)op; (void)req; (void)req_len;
    return CART_OK;
}

static cart_step_status_t t06_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                   const cart_guest_ops_t *ops, const cart_event_t *ev,
                                   uint32_t insn, uint64_t dl)
{
    (void)r; (void)insn; (void)dl;
    t06_ctx_t *c = (t06_ctx_t *)ctx;
    if (!ev) return CART_STEP_WAITING;
    if (ev->type == CART_EV_APP_START) return CART_STEP_WAITING;

    if (ev->type == CART_EV_UI && ev->arg0 == 100u) {
        assert(ops->svc_start(host, c->svc_id, 1u, NULL, 0u, &c->last_req_id) == CART_OK);
        return CART_STEP_WAITING;
    }
    if (ev->type == CART_EV_UI && ev->arg0 == 200u) {
        /* Fill 4 slots and verify 5th returns BUSY */
        uint32_t rids[4];
        for (int i = 0; i < 4; ++i) {
            assert(ops->svc_start(host, c->svc_id, 1u, NULL, 0u, &rids[i]) == CART_OK);
            assert(cart_complete_async(host, cart_host_app_gen(host), rids[i], CART_OK, NULL, 0u, NULL) == CART_OK);
        }
        uint32_t extra = 0u;
        assert(ops->svc_start(host, c->svc_id, 1u, NULL, 0u, &extra) == CART_ERR_BUSY);
        c->last_req_id = rids[3]; /* remember last slot's req_id */
        return CART_STEP_WAITING;
    }

    if (ev->type == CART_EV_KEY) {
        ++c->fifo_seen;
        if (c->seq_count < 128u) c->seq[c->seq_count++] = 1u;
    } else if (ev->type == CART_EV_ASYNC_DONE) {
        ++c->ready_seen;
        if (c->seq_count < 128u) c->seq[c->seq_count++] = 2u;
        if (c->completed_count < 256u) c->completed_reqs[c->completed_count++] = ev->arg0;
        if (c->requeue_on_done) {
            uint32_t nr = 0u;
            assert(ops->svc_start(host, c->svc_id, 1u, NULL, 0u, &nr) == CART_OK);
            assert(cart_complete_async(host, cart_host_app_gen(host), nr, CART_OK, NULL, 0u, NULL) == CART_OK);
        }
    }
    if (c->slice_once) {
        c->slice_once = false;
        return CART_STEP_BUDGET_HIT;
    }
    return CART_STEP_WAITING;
}

typedef struct {
    uint16_t      svc_id;
    uint32_t      req_id;
    uint32_t      done_count;
    uint32_t      dtor_calls;
    cart_handle_t handle;
} t06_res_ctx_t;

static void t06_res_dtor(void *ptr, void *ctx)
{
    (void)ptr;
    ++((t06_res_ctx_t *)ctx)->dtor_calls;
}

static cart_step_status_t t06_res_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                       const cart_guest_ops_t *ops, const cart_event_t *ev,
                                       uint32_t insn, uint64_t dl)
{
    (void)r; (void)insn; (void)dl;
    t06_res_ctx_t *c = (t06_res_ctx_t *)ctx;
    if (ev && ev->type == CART_EV_UI) {
        assert(ops->svc_start(host, c->svc_id, 1u, NULL, 0u, &c->req_id) == CART_OK);
    } else if (ev && ev->type == CART_EV_ASYNC_DONE) {
        ++c->done_count;
        c->handle = ev->handle;
        assert(ev->arg0 == c->req_id && ev->arg1 == CART_OK);
        assert(ops->handle_drop(host, ev->handle) == CART_OK);
    }
    return CART_STEP_WAITING;
}

static void t06_full_table_dtor_budget(bool pump_cap, int outcome);

/* R3-1: a completion that misses the pump deadline keeps its slot and resource. */
static void t06_done_across_pump_deadline(uint32_t limit, int outcome) /* 0=deliver, 1=switch, 2=shutdown */
{
    env_init(&g_env);
    static t06_res_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    mock_runner_init(&g_runner, t06_res_step, &ctx);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    static const cart_service_t svc = {
        .name = "fast", .version = 1u, .memory = {.max_app_bytes = UINT32_MAX},
        .call_async = t06_noop_async
    };
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.async_table_cap = 1u;
    g_cfg.handle_table_cap = 1u;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_register_service(host, &svc, &ctx.svc_id) == CART_OK);
    assert(cart_host_request_switch(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    const uint32_t gen = cart_host_app_gen(host);

    assert(post_ev(host, CART_EV_UI, 0u, gen, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u); /* last regular dispatch was FIFO, READY goes next */
    static uint8_t surf = 1u;
    const cart_async_resource_t res = {CART_TYPE_SURFACE, &surf, t06_res_dtor, &ctx};
    assert(cart_complete_async(host, gen, ctx.req_id, CART_OK, NULL, 0u, &res) == CART_OK);
    assert(post_ev(host, CART_EV_KEY, 0u, gen, 0u, 0u, 0) == CART_OK);
    mock_runner_clear_log(&g_runner);

    const cart_pump_result_t r = pump_across_deadline(host, &g_env, limit);
    assert(r.needs_more);
    assert(ctx.done_count == ((limit == 4000u) ? 0u : 1u));
    assert(ctx.dtor_calls == ctx.done_count);

    if (outcome == 0) {
        for (int i = 0; i < 3; ++i) cart_host_pump(host, 50000u, 4000u);
        /* The missed dispatch did not consume READY's turn. */
        assert(g_runner.log_count == 2u);
        assert(g_runner.log[0].ev.type == CART_EV_ASYNC_DONE && !g_runner.log[0].is_resume);
        assert(g_runner.log[1].ev.type == CART_EV_KEY);
        assert(ctx.done_count == 1u && ctx.dtor_calls == 1u && ctx.handle != CART_HANDLE_INVALID);

        /* The only handle and completion slots are reusable in the same generation. */
        const cart_handle_t h = cart_handle_create(host, CART_TYPE_SURFACE, CART_SCOPE_APP,
                                                   &surf, NULL, NULL);
        assert(h != CART_HANDLE_INVALID && cart_handle_release(host, h) == CART_OK);
        assert(post_ev(host, CART_EV_UI, 0u, gen, 0u, 0u, 0) == CART_OK);
        pump_until_running(host, 8u);
        assert(cart_complete_async(host, gen, ctx.req_id, CART_OK, NULL, 0u, &res) == CART_OK);
        pump_until_running(host, 8u);
        assert(ctx.done_count == 2u && ctx.dtor_calls == 2u);
        assert(cart_host_app_gen(host) == gen);
    } else if (outcome == 1) {
        assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);
        pump_until_running(host, 16u);
        assert(g_runner.loaded_image == g_img_b);
        assert(ctx.done_count == 0u && ctx.dtor_calls == 1u);
        assert(count_logged(&g_runner, CART_EV_KEY) == 0u);
    }

    cart_host_shutdown(host);
    if (outcome == 2) assert(ctx.done_count == 0u && ctx.dtor_calls == 1u);
    const uint32_t dtors = ctx.dtor_calls;
    assert(cart_host_destroy(host) == CART_OK);
    assert(ctx.dtor_calls == dtors);
    env_destroy(&g_env);
}

static void t06_r5_deferred_ready_then_other_side(void);
static void t06_r5_deferred_key_then_ready(void);
static void t06_r5_deferred_resource_outcomes(void);
static void t08_r5_deferred_event_then_launch_failed(bool use_ready);

static void test_t06_async_full_fifo_and_fairness(void)
{
    env_init(&g_env);
    static t06_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    mock_runner_init(&g_runner, t06_step, &ctx);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    const cart_service_t svc = {
        .name = "fast", .version = 1u, .memory = {.max_app_bytes = UINT32_MAX},
        .call_async = t06_noop_async
    };
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.event_queue_cap = 2u;
    g_cfg.async_table_cap = 4u;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_register_service(host, &svc, &ctx.svc_id) == CART_OK);

    assert(cart_host_request_switch(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    const uint32_t gen = cart_host_app_gen(host);

    /* Part A: Accept 1 async request, fill FIFO completely, then complete async */
    assert(post_ev(host, CART_EV_UI, 0u, gen, 0u, 100u, 0) == CART_OK);
    pump_until_running(host, 8u);
    const uint32_t req = ctx.last_req_id;

    assert(post_ev(host, CART_EV_KEY, 0u, gen, 0u, 0u, 0) == CART_OK);
    assert(post_ev(host, CART_EV_KEY, 0u, gen, 0u, 0u, 0) == CART_OK);
    assert(post_ev(host, CART_EV_KEY, 0u, gen, 0u, 0u, 0) == CART_ERR_OVERFLOW); /* FIFO 100% full */

    assert(cart_complete_async(host, gen, req, CART_OK, NULL, 0u, NULL) == CART_OK);
    assert(cart_complete_async(host, gen, req, CART_OK, NULL, 0u, NULL) == CART_ERR_STALE); /* dup */
    pump_until_running(host, 16u);
    assert(ctx.ready_seen == 1u && ctx.fifo_seen == 2u);

    /* Part B (R2-6): 128 continuous competing dispatches + cursor rotation to last slot */
    memset(&ctx.seq, 0, sizeof(ctx.seq));
    ctx.seq_count = 0u;
    ctx.completed_count = 0u;
    ctx.requeue_on_done = true;
    assert(post_ev(host, CART_EV_UI, 0u, gen, 0u, 200u, 0) == CART_OK);
    cart_host_pump(host, 50000u, 4000u); /* executes fill4 (last_pick = FIFO) */
    const uint32_t fourth_req = ctx.last_req_id;

    bool saw_fourth = false;
    uint32_t fourth_dispatch_idx = 999u;
    ctx.slice_once = true; /* ensure continuation slice does NOT break alternation */
    for (unsigned step = 0; step < 140u && ctx.seq_count < 128u; ++step) {
        (void)post_ev(host, CART_EV_KEY, 0u, gen, 0u, 0u, 0);
        cart_host_pump(host, 50000u, 4000u);
        if (!saw_fourth) {
            for (uint32_t j = 0; j < ctx.completed_count; ++j) {
                if (ctx.completed_reqs[j] == fourth_req) {
                    saw_fourth = true;
                    fourth_dispatch_idx = ctx.seq_count;
                }
            }
        }
    }
    assert(ctx.seq_count == 128u);
    /* First dispatch after fill4 (which was FIFO) must be READY, then strict alternation! */
    for (uint32_t i = 0; i < 128u; ++i) {
        assert(ctx.seq[i] == ((i % 2u == 0u) ? 2u : 1u));
    }
    assert(saw_fourth && fourth_dispatch_idx <= 2u * 4u);

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);

    t06_done_across_pump_deadline(4000u, 0);
    t06_done_across_pump_deadline(4001u, 0);
    t06_done_across_pump_deadline(4000u, 1);
    t06_done_across_pump_deadline(4000u, 2);

    t06_full_table_dtor_budget(true, 0);
    t06_full_table_dtor_budget(false, 0);
    t06_full_table_dtor_budget(true, 1);
    t06_full_table_dtor_budget(true, 2);
}

static void t06_commit_dtor_crosses_deadline(void);
static void t06_created_handle_survives_other_slot(bool other_has_resource, uint16_t type);

static void test_t06_r5_deferred_dispatch(void)
{
    t06_r5_deferred_ready_then_other_side();
    t06_r5_deferred_key_then_ready();
    t06_r5_deferred_resource_outcomes();
    t06_commit_dtor_crosses_deadline();
    t06_created_handle_survives_other_slot(true, CART_TYPE_SURFACE);
    t06_created_handle_survives_other_slot(false, CART_TYPE_SURFACE);
    t06_created_handle_survives_other_slot(true, CART_TYPE_BLOB);
}

/* R4-1: destructor time after a full handle table must not start a late slice
 * or consume the app execution budget. outcome: 0=deliver, 1=switch, 2=shutdown. */
typedef struct {
    test_env_t   *env;
    uint16_t      svc_id;
    uint32_t      req_id;
    uint32_t      done_count;
    uint32_t      dtor_calls;
    uint64_t      dtor_cost_us;
    uint64_t      entry_us;
    uint64_t      deadline_us;
    int32_t       status;
    cart_handle_t handle;
} t06_r4_ctx_t;

static void t06_r4_dtor(void *ptr, void *ctx)
{
    (void)ptr;
    t06_r4_ctx_t *c = (t06_r4_ctx_t *)ctx;
    ++c->dtor_calls;
    env_advance_us(c->env, c->dtor_cost_us);
}

static cart_step_status_t t06_r4_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                      const cart_guest_ops_t *ops, const cart_event_t *ev,
                                      uint32_t insn, uint64_t dl)
{
    (void)r; (void)insn;
    t06_r4_ctx_t *c = (t06_r4_ctx_t *)ctx;
    if (ev && ev->type == CART_EV_UI) {
        assert(ops->svc_start(host, c->svc_id, 1u, NULL, 0u, &c->req_id) == CART_OK);
        return CART_STEP_WAITING;
    }
    if (ev && ev->type == CART_EV_ASYNC_DONE) {
        ++c->done_count;
        c->status = ev->arg1;
        c->handle = ev->handle;
        c->entry_us = env_now_us(c->env);
        c->deadline_us = dl;
        assert(ev->arg0 == c->req_id);
        if (dl && c->entry_us >= dl) return CART_STEP_BUDGET_HIT;
    }
    return CART_STEP_WAITING;
}

static cart_pump_result_t pump_r4_ready_deadline(cart_host_t *host, test_env_t *e)
{
    static const uint32_t reads[] = {0u, 3998u, 3999u};
    pthread_mutex_lock(&e->alloc_mu);
    e->script_base_us = e->now_us;
    e->script = reads;
    e->script_left = 3u;
    pthread_mutex_unlock(&e->alloc_mu);
    const cart_pump_result_t r = cart_host_pump(host, 50000u, 4000u);
    assert(e->script_left == 0u);
    return r;
}

static void t06_full_table_dtor_budget(bool pump_cap, int outcome)
{
    env_init(&g_env);
    static t06_r4_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.env = &g_env;
    ctx.dtor_cost_us = pump_cap ? 2u : 1000u;
    mock_runner_init(&g_runner, t06_r4_step, &ctx);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    static const cart_service_t svc = {
        .name = "fast", .version = 1u, .memory = {.max_app_bytes = UINT32_MAX},
        .call_async = t06_noop_async
    };
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.handle_table_cap = 1u;
    g_cfg.async_table_cap = 1u;
    if (outcome == 0 && pump_cap) {
        g_cfg.mode = CART_HOST_MODE_SINGLE_APP;
        g_cfg.home_app_id = NULL;
        g_cfg.fallback_app_id = NULL;
    }
    if (!pump_cap) {
        g_cfg.event_wall_timeout_ms = 0u;
        g_cfg.event_exec_timeout_ms = 1u; /* 1,000 us */
        g_cfg.mode = CART_HOST_MODE_SINGLE_APP;
        g_cfg.home_app_id = NULL;
        g_cfg.fallback_app_id = NULL;
    }
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_register_service(host, &svc, &ctx.svc_id) == CART_OK);
    const char *boot_id = (g_cfg.mode == CART_HOST_MODE_SINGLE_APP) ? "appA" : "home";
    assert(cart_host_request_switch(host, boot_id, NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    const uint32_t gen = cart_host_app_gen(host);

    static uint8_t occupy = 1u;
    static uint8_t surf = 2u;
    const cart_handle_t filled =
        cart_handle_create(host, CART_TYPE_SURFACE, CART_SCOPE_APP, &occupy, NULL, NULL);
    assert(filled != CART_HANDLE_INVALID);

    assert(post_ev(host, CART_EV_UI, 0u, gen, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u);
    const cart_async_resource_t res = {CART_TYPE_SURFACE, &surf, t06_r4_dtor, &ctx};
    assert(cart_complete_async(host, gen, ctx.req_id, CART_OK, NULL, 0u, &res) == CART_OK);
    mock_runner_clear_log(&g_runner);

    cart_pump_result_t r;
    if (pump_cap) {
        r = pump_r4_ready_deadline(host, &g_env);
    } else {
        r = cart_host_pump(host, 50000u, 0u);
    }

    if (pump_cap && outcome == 0) {
        assert(ctx.done_count == 0u && g_runner.log_count == 0u);
        assert(ctx.dtor_calls == 1u && r.needs_more);
        r = cart_host_pump(host, 50000u, 4000u);
        assert(ctx.done_count == 1u && ctx.status == CART_ERR_NOMEM);
        assert(ctx.handle == CART_HANDLE_INVALID && ctx.dtor_calls == 1u);
        assert(g_runner.log_count == 1u && !g_runner.log[0].is_resume);
        assert(g_runner.log[0].ev.type == CART_EV_ASYNC_DONE);
        assert(cart_host_app_gen(host) == gen);
    } else if (!pump_cap) {
        assert(cart_host_app_gen(host) == gen);
        assert(ctx.done_count == 1u && ctx.status == CART_ERR_NOMEM);
        assert(ctx.handle == CART_HANDLE_INVALID && ctx.dtor_calls == 1u);
        assert(ctx.deadline_us == ctx.entry_us + 1000u);
        assert(r.stop_reason == CART_STOP_NONE);
    } else {
        assert(ctx.done_count == 0u && ctx.dtor_calls == 1u && r.needs_more);
        if (outcome == 1) {
            assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);
            pump_until_running(host, 16u);
            assert(g_runner.loaded_image == g_img_b);
            assert(ctx.done_count == 0u && ctx.dtor_calls == 1u);
        }
    }

    cart_host_shutdown(host);
    if (outcome == 2) assert(ctx.done_count == 0u && ctx.dtor_calls == 1u);
    const uint32_t dtors = ctx.dtor_calls;
    assert(cart_host_destroy(host) == CART_OK);
    assert(ctx.dtor_calls == dtors);
    env_destroy(&g_env);
}

/* Commit-path handle creation can fail if the table fills after prepare.
 * The destructor then runs while the READY slot still owns the result. */
static void t06_commit_dtor_crosses_deadline(void)
{
    static const uint32_t reads[] = {0u, 3998u, 3999u, 3999u};
    env_init(&g_env);
    static t06_r4_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.env = &g_env;
    ctx.dtor_cost_us = 2u;
    mock_runner_init(&g_runner, t06_r4_step, &ctx);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    static const cart_service_t svc = {
        .name = "fast", .version = 1u, .memory = {.max_app_bytes = UINT32_MAX},
        .call_async = t06_noop_async
    };
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.handle_table_cap = 1u;
    g_cfg.async_table_cap = 1u;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_register_service(host, &svc, &ctx.svc_id) == CART_OK);
    assert(cart_host_request_switch(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    const uint32_t gen = cart_host_app_gen(host);

    assert(post_ev(host, CART_EV_UI, 0u, gen, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u);
    static uint8_t surf = 2u;
    const cart_async_resource_t res = {CART_TYPE_SURFACE, &surf, t06_r4_dtor, &ctx};
    assert(cart_complete_async(host, gen, ctx.req_id, CART_OK, NULL, 0u, &res) == CART_OK);
    mock_runner_clear_log(&g_runner);

    pthread_mutex_lock(&g_env.alloc_mu);
    g_env.fill_handle_on_nth = 3u; /* query, prepare, then READY commit check */
    g_env.hook_host = host;
    g_env.hook_obj = 1u;
    pthread_mutex_unlock(&g_env.alloc_mu);

    const cart_pump_result_t r = pump_with_clock_reads(host, &g_env, 4000u, reads, 4u);
    pthread_mutex_lock(&g_env.alloc_mu);
    g_env.fill_handle_on_nth = 0u;
    g_env.hook_host = NULL;
    pthread_mutex_unlock(&g_env.alloc_mu);

    assert(!r.did_work && r.needs_more && g_runner.log_count == 0u);
    assert(ctx.done_count == 0u && ctx.dtor_calls == 1u);

    const cart_pump_result_t next = cart_host_pump(host, 50000u, 4000u);
    assert(next.did_work && ctx.done_count == 1u && ctx.status == CART_ERR_NOMEM);
    assert(ctx.handle == CART_HANDLE_INVALID && ctx.dtor_calls == 1u);
    assert(cart_host_app_gen(host) == gen);

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);
}

typedef struct {
    uint16_t      svc_id;
    uint32_t      req_id[2];
    uint32_t      done[2];
    cart_handle_t handle[2];
    uint16_t      flags[2];
    uint32_t      dtor_calls[2];
} t06_pair_ctx_t;

static void t06_pair_dtor(void *ptr, void *ctx)
{
    (void)ptr;
    ++*(uint32_t *)ctx;
}

static cart_step_status_t t06_pair_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                        const cart_guest_ops_t *ops, const cart_event_t *ev,
                                        uint32_t insn, uint64_t dl)
{
    (void)r; (void)insn; (void)dl;
    t06_pair_ctx_t *c = (t06_pair_ctx_t *)ctx;
    if (!ev) return CART_STEP_WAITING;
    for (uint32_t i = 0u; i < 2u; ++i) {
        if (ev->type == CART_EV_UI) {
            assert(ops->svc_start(host, c->svc_id, 1u, NULL, 0u, &c->req_id[i]) == CART_OK);
        } else if (ev->type == CART_EV_ASYNC_DONE && ev->arg0 == c->req_id[i]) {
            assert(ev->arg1 == (int32_t)CART_OK);
            ++c->done[i];
            c->handle[i] = ev->handle;
            c->flags[i] = ev->flags;
            if (ev->handle != CART_HANDLE_INVALID) {
                assert(ops->handle_drop(host, ev->handle) == CART_OK);
            }
        }
    }
    return CART_STEP_WAITING;
}

/* The pump expires after slot 1 got its handle. Slot 0 then completes and is
 * dispatched first; slot 1 must still deliver its own handle. */
static void t06_created_handle_survives_other_slot(bool other_has_resource, uint16_t type)
{
    static const uint32_t reads[] = {0u, 3998u, 3998u, 3998u, 3999u, 4000u};
    env_init(&g_env);
    static t06_pair_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    mock_runner_init(&g_runner, t06_pair_step, &ctx);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    static const cart_service_t svc = {
        .name = "fast", .version = 1u, .memory = {.max_app_bytes = UINT32_MAX},
        .call_async = t06_noop_async
    };
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.async_table_cap = 2u;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_register_service(host, &svc, &ctx.svc_id) == CART_OK);
    assert(cart_host_request_switch(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    const uint32_t gen = cart_host_app_gen(host);
    assert(post_ev(host, CART_EV_UI, 0u, gen, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u);

    static uint8_t obj[2];
    const cart_async_resource_t res0 = {type, &obj[0], t06_pair_dtor, &ctx.dtor_calls[0]};
    const cart_async_resource_t res1 = {type, &obj[1], t06_pair_dtor, &ctx.dtor_calls[1]};
    assert(cart_complete_async(host, gen, ctx.req_id[1], CART_OK, NULL, 0u, &res1) == CART_OK);
    const cart_pump_result_t r = pump_with_clock_reads(host, &g_env, 4000u, reads, 6u);
    assert(!r.did_work && r.needs_more && ctx.done[1] == 0u);
    assert(host->handle_used == 1u); /* expired after creation, not before */

    assert(cart_complete_async(host, gen, ctx.req_id[0], CART_OK, NULL, 0u,
                               other_has_resource ? &res0 : NULL) == CART_OK);
    pump_until_running(host, 8u);
    const uint16_t flags = type == CART_TYPE_BLOB ? (uint16_t)CART_EV_FLAG_PAYLOAD_BLOB
                                                  : (uint16_t)CART_EV_FLAG_NONE;
    assert(ctx.done[0] == 1u && ctx.done[1] == 1u);
    assert((ctx.handle[0] != CART_HANDLE_INVALID) == other_has_resource);
    assert(ctx.handle[1] != CART_HANDLE_INVALID && ctx.flags[1] == flags);
    assert(ctx.dtor_calls[0] == (other_has_resource ? 1u : 0u) && ctx.dtor_calls[1] == 1u);
    assert(host->handle_used == 0u);

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    assert(ctx.dtor_calls[1] == 1u);
    env_destroy(&g_env);
}

/* R5: last dispatch was UI/FIFO; KEY deferred; async completes before the next pump. */
static void t06_r5_deferred_key_then_ready(void)
{
    env_init(&g_env);
    static t06_res_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    mock_runner_init(&g_runner, t06_res_step, &ctx);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    static const cart_service_t svc = {
        .name = "fast", .version = 1u, .memory = {.max_app_bytes = UINT32_MAX},
        .call_async = t06_noop_async
    };
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.async_table_cap = 1u;
    g_cfg.handle_table_cap = 1u;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_register_service(host, &svc, &ctx.svc_id) == CART_OK);
    assert(cart_host_request_switch(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    const uint32_t gen = cart_host_app_gen(host);

    assert(post_ev(host, CART_EV_UI, 0u, gen, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u); /* last regular dispatch was FIFO */
    assert(post_ev(host, CART_EV_KEY, 0u, gen, 0u, 0u, 0) == CART_OK);
    mock_runner_clear_log(&g_runner);

    const cart_pump_result_t expired = pump_after_dequeue_deadline(host, &g_env, 4000u);
    assert(!expired.did_work && expired.needs_more && g_runner.log_count == 0u);

    static uint8_t surf = 1u;
    const cart_async_resource_t res = {CART_TYPE_SURFACE, &surf, t06_res_dtor, &ctx};
    assert(cart_complete_async(host, gen, ctx.req_id, CART_OK, NULL, 0u, &res) == CART_OK);
    pump_until_running(host, 8u);
    assert(g_runner.log_count == 2u);
    assert(g_runner.log[0].ev.type == CART_EV_ASYNC_DONE && !g_runner.log[0].is_resume);
    assert(g_runner.log[1].ev.type == CART_EV_KEY);
    assert(ctx.done_count == 1u && ctx.dtor_calls == 1u);

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);
}

typedef struct {
    uint16_t      svc_id;
    uint32_t      req_id;
    uint32_t      done_count;
    uint32_t      fail_count;
    uint32_t      key_count;
    uint32_t      dtor_calls;
    uint16_t      order[8];
    uint32_t      order_count;
    cart_handle_t handle;
} t06_r5_ctx_t;

static void t06_r5_dtor(void *ptr, void *ctx)
{
    (void)ptr;
    ++((t06_r5_ctx_t *)ctx)->dtor_calls;
}

static cart_step_status_t t06_r5_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                      const cart_guest_ops_t *ops, const cart_event_t *ev,
                                      uint32_t insn, uint64_t dl)
{
    (void)r; (void)insn; (void)dl;
    t06_r5_ctx_t *c = (t06_r5_ctx_t *)ctx;
    if (!ev) return CART_STEP_WAITING;
    if (ev->type == CART_EV_APP_START) return CART_STEP_WAITING;
    if (c->order_count < 8u) c->order[c->order_count++] = ev->type;
    if (ev->type == CART_EV_UI) {
        assert(ops->svc_start(host, c->svc_id, 1u, NULL, 0u, &c->req_id) == CART_OK);
        if (ev->arg0 == 1u) assert(ops->launch_app(host, "appB", NULL, 0u) == CART_OK);
    } else if (ev->type == CART_EV_ASYNC_DONE) {
        ++c->done_count;
        c->handle = ev->handle;
        if (ev->handle != CART_HANDLE_INVALID) {
            assert(ops->handle_drop(host, ev->handle) == CART_OK);
        }
    } else if (ev->type == CART_EV_LAUNCH_FAILED) {
        ++c->fail_count;
    } else if (ev->type == CART_EV_KEY) {
        ++c->key_count;
    }
    return CART_STEP_WAITING;
}

static cart_host_t *t06_r5_boot(t06_r5_ctx_t *ctx, bool delay_preflight, bool bad_b)
{
    env_init(&g_env);
    memset(ctx, 0, sizeof(*ctx));
    mock_runner_init(&g_runner, t06_r5_step, ctx);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
    mock_app_entry_t *b = mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);
    if (bad_b) b->manifest.abi_ver = 99u;
    if (delay_preflight) b->inspect_delay_polls = 2u;
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    static const cart_service_t svc = {
        .name = "fast", .version = 1u, .memory = {.max_app_bytes = UINT32_MAX},
        .call_async = t06_noop_async
    };
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.home_app_id = "fallback";
    g_cfg.async_table_cap = 1u;
    g_cfg.handle_table_cap = 1u;
    g_cfg.event_queue_cap = 1u;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_register_service(host, &svc, &ctx->svc_id) == CART_OK);
    assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    return host;
}

/* Deferred READY, then the other side (FIFO KEY) becomes ready: READY still wins
 * because the missed dispatch did not consume its turn. Resource dtor once. */
static void t06_r5_deferred_ready_then_other_side(void)
{
    static t06_r5_ctx_t ctx;
    cart_host_t *host = t06_r5_boot(&ctx, false, false);
    const uint32_t gen = cart_host_app_gen(host);

    assert(post_ev(host, CART_EV_UI, 0u, gen, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u);
    static uint8_t surf = 1u;
    const cart_async_resource_t res = {CART_TYPE_SURFACE, &surf, t06_r5_dtor, &ctx};
    assert(cart_complete_async(host, gen, ctx.req_id, CART_OK, NULL, 0u, &res) == CART_OK);
    mock_runner_clear_log(&g_runner);
    ctx.order_count = 0u;

    const cart_pump_result_t expired = pump_after_dequeue_deadline(host, &g_env, 4000u);
    assert(!expired.did_work && expired.needs_more && ctx.done_count == 0u);
    assert(post_ev(host, CART_EV_KEY, 0u, gen, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u);
    assert(ctx.order_count == 2u);
    assert(ctx.order[0] == CART_EV_ASYNC_DONE && ctx.order[1] == CART_EV_KEY);
    assert(ctx.done_count == 1u && ctx.dtor_calls == 1u);

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);
}

/* Deferred READY with a resource: deliver / switch / shutdown each destroy once.
 * Also: deferred KEY, then preflight fails, LAUNCH_FAILED is delivered first. */
static void t06_r5_deferred_resource_outcomes(void)
{
    for (int outcome = 0; outcome < 3; ++outcome) {
        static t06_r5_ctx_t ctx;
        cart_host_t *host = t06_r5_boot(&ctx, false, false);
        const uint32_t gen = cart_host_app_gen(host);
        assert(post_ev(host, CART_EV_UI, 0u, gen, 0u, 0u, 0) == CART_OK);
        pump_until_running(host, 8u);
        static uint8_t surf = 1u;
        const cart_async_resource_t res = {CART_TYPE_SURFACE, &surf, t06_r5_dtor, &ctx};
        assert(cart_complete_async(host, gen, ctx.req_id, CART_OK, NULL, 0u, &res) == CART_OK);
        mock_runner_clear_log(&g_runner);
        ctx.order_count = 0u;

        const cart_pump_result_t expired = pump_after_dequeue_deadline(host, &g_env, 4000u);
        assert(expired.needs_more && ctx.done_count == 0u);

        if (outcome == 0) {
            pump_until_running(host, 8u);
            assert(ctx.done_count == 1u && ctx.dtor_calls == 1u);
            assert(ctx.handle != CART_HANDLE_INVALID);
        } else if (outcome == 1) {
            assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);
            pump_until_running(host, 16u);
            assert(ctx.done_count == 0u && ctx.dtor_calls == 1u);
        }

        cart_host_shutdown(host);
        if (outcome == 2) assert(ctx.done_count == 0u && ctx.dtor_calls == 1u);
        const uint32_t dtors = ctx.dtor_calls;
        assert(cart_host_destroy(host) == CART_OK);
        assert(ctx.dtor_calls == dtors);
        env_destroy(&g_env);
    }
}

/* =========================================================================
 * T07: R1-P2-3 Launch Args Deep Copy, 65 B Overflow & 1 KB Blob Read
 * ========================================================================= */
typedef struct {
    uint8_t       got_args[64];
    uint16_t      got_args_len;
    uint8_t       blob_copy[1024];
    uint32_t      blob_total;
    bool          blob_read_ok;
    uint32_t      blob_dtor_calls;
} t07_ctx_t;

static void t07_blob_dtor(void *ptr, void *ctx)
{
    (void)ptr;
    t07_ctx_t *c = (t07_ctx_t *)ctx;
    ++c->blob_dtor_calls;
}

static cart_step_status_t t07_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                   const cart_guest_ops_t *ops, const cart_event_t *ev,
                                   uint32_t insn, uint64_t dl)
{
    (void)r; (void)insn; (void)dl;
    t07_ctx_t *c = (t07_ctx_t *)ctx;
    if (!ev) return CART_STEP_WAITING;
    if (ev->type == CART_EV_APP_START) {
        c->got_args_len = ev->payload_len;
        memcpy(c->got_args, ev->payload, ev->payload_len);
    } else if (ev->type == CART_EV_ASYNC_DONE && (ev->flags & CART_EV_FLAG_PAYLOAD_BLOB)) {
        uint32_t off = 0u;
        while (off < sizeof(c->blob_copy)) {
            size_t n = 256u;
            assert(ops->blob_read(host, ev->handle, off, c->blob_copy + off, &n, &c->blob_total) == CART_OK);
            assert(n == 256u);
            off += (uint32_t)n;
        }
        size_t eof = 16u;
        uint8_t dummy[16];
        assert(ops->blob_read(host, ev->handle, 1024u, dummy, &eof, NULL) == CART_OK && eof == 0u);
        c->blob_read_ok = true;
    } else if (ev->type == CART_EV_UI) {
        uint32_t req = 0u;
        assert(ops->svc_start(host, 1u, 1u, NULL, 0u, &req) == CART_OK);
        c->blob_total = req; /* stash req_id temporarily */
    }
    return CART_STEP_WAITING;
}

static void test_t07_launch_args_and_blob(void)
{
    env_init(&g_env);
    static t07_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    mock_runner_init(&g_runner, t07_step, &ctx);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    const cart_service_t svc = {
        .name = "blobsvc", .version = 1u, .memory = {.max_app_bytes = UINT32_MAX},
        .call_async = t06_noop_async
    };
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_register_service(host, &svc, NULL) == CART_OK);

    /* 65-byte args rejected synchronously without changing state */
    static uint8_t too_big[65];
    memset(too_big, 0x42, sizeof(too_big));
    assert(cart_host_request_switch(host, "home", too_big, sizeof(too_big)) == CART_ERR_OVERFLOW);

    /* 64-byte args deep-copied before return; overwrite caller buffer immediately */
    static uint8_t args[64];
    for (size_t i = 0; i < 64u; ++i) args[i] = (uint8_t)(i + 1u);
    assert(cart_host_request_switch(host, "home", args, sizeof(args)) == CART_OK);
    memset(args, 0xFF, sizeof(args));

    pump_until_running(host, 16u);
    assert(ctx.got_args_len == 64u);
    for (size_t i = 0; i < 64u; ++i) assert(ctx.got_args[i] == (uint8_t)(i + 1u));

    /* 1 KB Blob transfer via CART_TYPE_BLOB + blob_read + auto reap on unload */
    const uint32_t gen = cart_host_app_gen(host);
    assert(post_ev(host, CART_EV_UI, 0u, gen, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u);
    const uint32_t req_id = ctx.blob_total;
    ctx.blob_total = 0u;

    static uint8_t blob_bytes[1024];
    for (size_t i = 0; i < sizeof(blob_bytes); ++i) blob_bytes[i] = (uint8_t)(i ^ 0x5Au);
    static cart_blob_desc_t blob_desc = {.data = blob_bytes, .len = sizeof(blob_bytes)};
    const cart_async_resource_t res = {CART_TYPE_BLOB, &blob_desc, t07_blob_dtor, &ctx};
    assert(cart_complete_async(host, gen, req_id, CART_OK, NULL, 0u, &res) == CART_OK);

    pump_until_running(host, 8u);
    assert(ctx.blob_read_ok && ctx.blob_total == 1024u);
    assert(memcmp(ctx.blob_copy, blob_bytes, sizeof(blob_bytes)) == 0);
    assert(ctx.blob_dtor_calls == 0u);

    cart_host_shutdown(host);
    assert(ctx.blob_dtor_calls == 1u);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);
}

/* =========================================================================
 * T08: Preflight Preserves Foreground + R2-5 No Failure Overwrite + R2-7 Bad ID
 * ========================================================================= */
typedef struct {
    bool        slice_phase;
    bool        tried_c_while_busy;
    cart_err_t  c_busy_rc;
    cart_err_t  c_after_rc;
    uint32_t    pause_seen;
    uint32_t    fail_count;
    cart_event_t fails[4];
} t08_ctx_t;

static cart_step_status_t t08_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                   const cart_guest_ops_t *ops, const cart_event_t *ev,
                                   uint32_t insn, uint64_t dl)
{
    (void)r; (void)insn; (void)dl;
    t08_ctx_t *c = (t08_ctx_t *)ctx;
    if (!ev) {
        /* Second slice of A's event: launch_fail_slot for B is pending -> C MUST get BUSY! */
        if (!c->tried_c_while_busy) {
            c->tried_c_while_busy = true;
            c->c_busy_rc = ops->launch_app(host, "appC", NULL, 0u);
        }
        return CART_STEP_WAITING;
    }
    if (ev->type == CART_EV_APP_PAUSE) {
        ++c->pause_seen;
    } else if (ev->type == CART_EV_UI && ev->arg0 == 1u) {
        assert(ops->launch_app(host, "appB", NULL, 0u) == CART_OK);
        return CART_STEP_BUDGET_HIT;
    } else if (ev->type == CART_EV_LAUNCH_FAILED) {
        assert(c->fail_count < 4u);
        c->fails[c->fail_count++] = *ev;
        if (c->fail_count == 1u) {
            /* Now that B's failure was delivered, launching C must be accepted! */
            c->c_after_rc = ops->launch_app(host, "appC", NULL, 0u);
        }
    }
    return CART_STEP_WAITING;
}

/* R3-1: a failure that misses the pump deadline still blocks new launches. */
static void t08_failure_across_pump_deadline(uint32_t limit, bool shutdown_early)
{
    env_init(&g_env);
    static t08_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    mock_runner_init(&g_runner, t08_step, &ctx);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
    mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true)->manifest.abi_ver = 99u;
    mock_loader_add_app(&g_loader, "appC", g_img_c, sizeof(g_img_c), true)->manifest.abi_ver = 98u;
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.home_app_id = "fallback";
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    const uint32_t gen = cart_host_app_gen(host);

    assert(post_ev(host, CART_EV_UI, 0u, gen, 0u, 1u, 0) == CART_OK);
    cart_host_pump(host, 50000u, 4000u); /* A launches B and yields */
    cart_host_pump(host, 50000u, 4000u); /* B fails preflight, A's slice finishes */
    assert(ctx.fail_count == 0u && ctx.c_busy_rc == CART_ERR_BUSY);

    const cart_pump_result_t r = pump_across_deadline(host, &g_env, limit);
    assert(r.needs_more);
    if (limit == 4000u) {
        assert(!r.did_work && ctx.fail_count == 0u);
        assert(cart_host_request_switch(host, "appC", NULL, 0u) == CART_ERR_BUSY);
    }

    if (shutdown_early) {
        cart_host_shutdown(host);
        cart_host_pump(host, 50000u, 4000u);
        assert(ctx.fail_count == 0u);
    } else {
        for (int i = 0; i < 6; ++i) cart_host_pump(host, 50000u, 4000u);
        /* B's failure once, then C, accepted from inside that delivery. */
        assert(ctx.fail_count == 2u && ctx.c_after_rc == CART_OK);
        cart_launch_fail_payload_t p0, p1;
        memcpy(&p0, ctx.fails[0].payload, sizeof(p0));
        memcpy(&p1, ctx.fails[1].payload, sizeof(p1));
        assert(strcmp(p0.app_id, "appB") == 0 && p0.expected == 99u);
        assert(strcmp(p1.app_id, "appC") == 0 && p1.expected == 98u);
        assert(ctx.pause_seen == 0u && cart_host_app_gen(host) == gen);
        cart_host_shutdown(host);
    }
    assert(cart_host_destroy(host) == CART_OK);
    assert(mock_loader_live_count(&g_loader) == 0u);
    env_destroy(&g_env);
}

static void test_t08_preflight_and_launch_fail_slot(void)
{
    env_init(&g_env);
    static t08_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    mock_runner_init(&g_runner, t08_step, &ctx);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
    mock_app_entry_t *b = mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);
    /* R2-7: Requesting "appB" reads manifest claiming "appC" -> CART_PF_MANIFEST_INVALID! */
    strcpy(b->manifest.id, "appC");
    mock_app_entry_t *c_app = mock_loader_add_app(&g_loader, "appC", g_img_c, sizeof(g_img_c), true);
    c_app->manifest.req_count = 1u;
    strcpy(c_app->manifest.requires_svc[0].name, "missing_svc");
    c_app->manifest.requires_svc[0].major_ver = 1u;
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.home_app_id = "fallback";
    g_cfg.event_queue_cap = 1u;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);

    assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    const uint32_t gen_a = cart_host_app_gen(host);
    static int obj = 1;
    const cart_handle_t h_a = cart_handle_create(host, CART_TYPE_USER + 1u, CART_SCOPE_APP, &obj, NULL, NULL);
    assert(h_a != CART_HANDLE_INVALID);

    /* Trigger A's sliced event that calls launch_app("appB") */
    assert(post_ev(host, CART_EV_UI, 0u, gen_a, 0u, 1u, 0) == CART_OK);
    cart_host_pump(host, 50000u, 4000u); /* A calls launch_app(B) -> BUDGET_HIT */
    /* Fill the 1-slot FIFO completely while A is in RUNNING_SLICE! */
    assert(post_ev(host, CART_EV_KEY, 0u, gen_a, 0u, 0u, 0) == CART_OK);

    /* Next pump: poll_candidate_preflight fails B -> fills launch_fail_slot;
     * A resumes slice and tries launch_app("appC") -> MUST get CART_ERR_BUSY! */
    cart_host_pump(host, 50000u, 4000u);
    assert(ctx.tried_c_while_busy && ctx.c_busy_rc == CART_ERR_BUSY);

    /* Subsequent pumps: B's failure delivered even though FIFO is full, then C accepted & fails! */
    pump_until_running(host, 16u);
    assert(ctx.pause_seen == 0u);
    assert(cart_host_app_gen(host) == gen_a);
    assert(cart_handle_get(host, h_a, CART_TYPE_USER + 1u) == &obj);
    assert(ctx.c_after_rc == CART_OK);
    assert(ctx.fail_count == 2u);

    cart_launch_fail_payload_t p0, p1;
    memcpy(&p0, ctx.fails[0].payload, sizeof(p0));
    memcpy(&p1, ctx.fails[1].payload, sizeof(p1));
    assert(ctx.fails[0].arg0 == CART_PF_MANIFEST_INVALID && strcmp(p0.app_id, "appB") == 0);
    assert(ctx.fails[1].arg0 == CART_PF_SVC_MISSING && strcmp(p1.app_id, "appC") == 0 &&
           strcmp(p1.detail_name, "missing_svc") == 0);

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);

    t08_failure_across_pump_deadline(4000u, false);
    t08_failure_across_pump_deadline(4001u, false);
    t08_failure_across_pump_deadline(4000u, true);
}

static void test_t08_r5_deferred_launch_failed(void)
{
    t08_r5_deferred_event_then_launch_failed(false);
    t08_r5_deferred_event_then_launch_failed(true);
}

/* R5-P2: a deferred ordinary event must not jump ahead of LAUNCH_FAILED.
 * use_ready=false defers KEY; use_ready=true defers ASYNC_DONE. */
static void t08_r5_deferred_event_then_launch_failed(bool use_ready)
{
    env_init(&g_env);
    static t06_r5_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    mock_runner_init(&g_runner, t06_r5_step, &ctx);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
    mock_app_entry_t *b = mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);
    b->manifest.abi_ver = 99u;
    b->inspect_delay_polls = 2u;
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    static const cart_service_t svc = {
        .name = "fast", .version = 1u, .memory = {.max_app_bytes = UINT32_MAX},
        .call_async = t06_noop_async
    };
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.home_app_id = "fallback";
    g_cfg.event_queue_cap = 1u;
    g_cfg.async_table_cap = 1u;
    g_cfg.handle_table_cap = 1u;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_register_service(host, &svc, &ctx.svc_id) == CART_OK);
    assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    const uint32_t gen = cart_host_app_gen(host);

    assert(post_ev(host, CART_EV_UI, 0u, gen, 0u, 1u, 0) == CART_OK);
    cart_host_pump(host, 50000u, 4000u); /* launch B, inspect still idle */
    cart_host_pump(host, 50000u, 4000u); /* first inspect poll PENDING */
    if (use_ready) {
        static uint8_t surf = 1u;
        const cart_async_resource_t res = {CART_TYPE_SURFACE, &surf, t06_r5_dtor, &ctx};
        assert(cart_complete_async(host, gen, ctx.req_id, CART_OK, NULL, 0u, &res) == CART_OK);
    } else {
        assert(post_ev(host, CART_EV_KEY, 0u, gen, 0u, 9u, 0) == CART_OK);
    }
    mock_runner_clear_log(&g_runner);
    ctx.order_count = 0u;
    ctx.fail_count = 0u;
    ctx.done_count = 0u;
    ctx.key_count = 0u;

    const cart_pump_result_t expired = pump_after_dequeue_deadline(host, &g_env, 4000u);
    assert(expired.needs_more && ctx.fail_count == 0u);
    assert(ctx.key_count == 0u && ctx.done_count == 0u);

    pump_until_running(host, 8u);
    assert(ctx.fail_count == 1u);
    assert(ctx.order_count >= 2u);
    assert(ctx.order[0] == CART_EV_LAUNCH_FAILED);
    if (use_ready) {
        assert(ctx.order[1] == CART_EV_ASYNC_DONE);
        assert(ctx.done_count == 1u && ctx.dtor_calls == 1u);
    } else {
        assert(ctx.order[1] == CART_EV_KEY && ctx.key_count == 1u);
    }
    assert(cart_host_app_gen(host) == gen);

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);
}

/* =========================================================================
 * T09: Two-Stage Loader TOCTOU, Sync Failure, Runner Load Failure & R2-1
 * ========================================================================= */
static void test_t09_two_stage_loader(void)
{
    env_init(&g_env);
    mock_runner_init(&g_runner, NULL, NULL);
    mock_loader_init(&g_loader, env_now_us, &g_env);

    mock_app_entry_t *bad_begin = mock_loader_add_app(&g_loader, "bad_begin", g_img_a, sizeof(g_img_a), true);
    bad_begin->begin_inspect_err = CART_ERR_IO;
    mock_app_entry_t *bad_body = mock_loader_add_app(&g_loader, "bad_body", g_img_b, sizeof(g_img_b), false);
    bad_body->body_err = CART_ERR_IO;
    mock_loader_add_app(&g_loader, "bad_rload", g_img_c, sizeof(g_img_c), false);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    cfg_only_runner(&g_cfg, &g_runner, CART_ARCH_RV32IM);
    loader_use_rv32im(&g_loader);
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);

    /* 1. begin_inspect sync failure must NOT call release_load */
    assert(cart_host_request_switch(host, "bad_begin", NULL, 0u) == CART_ERR_IO);
    assert(g_loader.release_count == 0u);

    /* 2. Stage 1 passes, Stage 2 fails (SD pulled) -> release_load(id, NULL) + fallback */
    assert(cart_host_request_switch(host, "bad_body", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(g_runner.loaded_image == g_img_fb);
    assert(g_loader.release_count == 1u);
    assert(strcmp(g_loader.releases[0].app_id, "bad_body") == 0 && g_loader.releases[0].buf == NULL);

    /* 3. Stage 2 succeeds (lends g_img_c), runner.load fails -> release_load(id, g_img_c) + fallback */
    g_runner.fail_next_load = CART_ERR_FAULT;
    assert(cart_host_request_switch(host, "bad_rload", NULL, 0u) == CART_OK);
    pump_until_running(host, 24u);
    assert(g_runner.loaded_image == g_img_fb);
    bool saw_exact_buf = false;
    for (uint32_t i = 0; i < g_loader.release_count; ++i) {
        if (strcmp(g_loader.releases[i].app_id, "bad_rload") == 0) {
            assert(g_loader.releases[i].buf == g_img_c);
            saw_exact_buf = true;
        }
    }
    assert(saw_exact_buf);

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    assert(mock_loader_live_count(&g_loader) == 0u);
    assert(g_loader.double_release_errors == 0u && g_loader.bad_buf_errors == 0u && g_loader.id_reuse_errors == 0u);
    env_destroy(&g_env);

    /* R3-3: cold-start cart_host_start owns an unaccepted first inspect. */
    env_init(&g_env);
    mock_runner_init(&g_runner, NULL, NULL);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_app_entry_t *home = mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    home->begin_inspect_err = CART_ERR_IO;
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_host_start(host, "home", NULL, 0u) == CART_ERR_IO);
    assert(g_loader.release_count == 0u);
    pump_until_running(host, 16u);
    assert(g_runner.loaded_image == g_img_fb);
    assert(g_loader.release_count == 0u);
    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    assert(g_loader.release_count == 1u); /* only the accepted fallback load_id */
    assert(strcmp(g_loader.releases[0].app_id, "fallback") == 0);
    env_destroy(&g_env);

    /* R4-2: a stale inspect diagnostic must not turn a later argument error
     * into fallback. After the arguments are fixed, start still succeeds. */
    env_init(&g_env);
    mock_runner_init(&g_runner, NULL, NULL);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_app_entry_t *bad = mock_loader_add_app(&g_loader, "bad", g_img_a, sizeof(g_img_a), true);
    bad->begin_inspect_err = CART_ERR_INVALID;
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_host_request_switch(host, "bad", NULL, 0u) == CART_ERR_INVALID);
    const uint32_t inspects = g_loader.begin_inspect_calls;
    const cart_pump_result_t idle = cart_host_pump(host, 50000u, 4000u);
    assert(idle.stop_reason == CART_STOP_NONE);
    assert(cart_host_start(host, "home", NULL, 1u) == CART_ERR_INVALID);
    assert(g_loader.begin_inspect_calls == inspects);
    const cart_pump_result_t after_bad = cart_host_pump(host, 50000u, 4000u);
    assert(after_bad.stop_reason == CART_STOP_NONE && g_runner.loaded_image == NULL);
    assert(cart_host_start(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(g_runner.loaded_image == g_img_home);
    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);
}

/* =========================================================================
 * T10: Service Version/Policy Parity + R2-7 Multi-Issue Visitor & Image Cap
 * ========================================================================= */
typedef struct {
    bool     deny_reader_for_weread;
    uint32_t auth_calls;
} t10_auth_t;

static bool t10_authorize(void *ctx, const char *app_id, const char *svc, uint16_t ver)
{
    t10_auth_t *a = (t10_auth_t *)ctx;
    ++a->auth_calls;
    if (a->deny_reader_for_weread && strcmp(app_id, "weread") == 0 &&
        strcmp(svc, "reader") == 0 && ver == 1u) {
        return false;
    }
    return true;
}

typedef struct {
    cart_preflight_diag_t items[16];
    bool                  opt[16];
    uint32_t              count;
} t10_visit_t;

static void t10_visitor(void *ctx, const cart_preflight_diag_t *diag, bool optional)
{
    t10_visit_t *v = (t10_visit_t *)ctx;
    assert(v->count < 16u);
    v->items[v->count] = *diag;
    v->opt[v->count] = optional;
    ++v->count;
}

static void test_t10_version_policy_and_visitor(void)
{
    env_init(&g_env);
    mock_runner_init(&g_runner, NULL, NULL);
    mock_loader_init(&g_loader, env_now_us, &g_env);

    t10_auth_t auth = {0};
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    cfg_only_runner(&g_cfg, &g_runner, CART_ARCH_RV32IM);
    g_cfg.max_app_image_bytes = 0u; /* 0 = unlimited even for non-XIP */
    g_cfg.authorize_svc = t10_authorize;
    g_cfg.authorize_ctx = &auth;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);

    /* Audio profile services: ui.tree, fs, kv, timer, audio, http (missing reader, archive, crypto, frontlight) */
    static const cart_service_t svcs[] = {
        {.name = "ui.tree", .version = 1u}, {.name = "fs", .version = 1u},
        {.name = "kv", .version = 1u},      {.name = "timer", .version = 1u},
        {.name = "audio", .version = 1u},   {.name = "http", .version = 1u},
        {.name = "reader", .version = 2u}   /* only v2 registered initially */
    };
    for (size_t i = 0; i < sizeof(svcs) / sizeof(svcs[0]); ++i) {
        assert(cart_register_service(host, &svcs[i], NULL) == CART_OK);
    }
    /* Duplicate (name, version) rejected */
    assert(cart_register_service(host, &svcs[0], NULL) == CART_ERR_BUSY);

    /* Build design §3.6 WeRead RV32IM manifest */
    static cart_manifest_t wr;
    memset(&wr, 0, sizeof(wr));
    strcpy(wr.id, "weread");
    wr.abi_ver = 1u;
    wr.arch = CART_ARCH_RV32IM;
    wr.ram_bytes = 256u * KIB;
    wr.image_bytes = 128u * KIB;
    wr.resources = (cart_resource_req_t){1536u * KIB, 3u * MIB};
    const char *reqs[] = {"ui.tree", "reader", "http", "fs", "kv", "timer", "archive", "crypto"};
    wr.req_count = 8u;
    for (uint8_t i = 0; i < wr.req_count; ++i) {
        strcpy(wr.requires_svc[i].name, reqs[i]);
        wr.requires_svc[i].major_ver = 1u;
    }
    wr.opt_count = 2u;
    strcpy(wr.optional_svc[0].name, "audio");      wr.optional_svc[0].major_ver = 1u;
    strcpy(wr.optional_svc[1].name, "frontlight"); wr.optional_svc[1].major_ver = 1u;

    static t10_visit_t vis;
    memset(&vis, 0, sizeof(vis));
    cart_preflight_diag_t first;
    uint32_t grant = 999u;
    assert(cart_host_check_manifest(host, "weread", &wr, false, &first, t10_visitor, &vis, &grant) == CART_ERR_VERSION);
    assert(grant == 0u);
    assert(first.reason == CART_PF_SVC_VER_MISMATCH && strcmp(first.detail_name, "reader") == 0 &&
           first.expected == 1u && first.actual == 2u);
    assert(vis.count == 4u);
    assert(!vis.opt[0] && strcmp(vis.items[0].detail_name, "reader") == 0);
    assert(!vis.opt[1] && strcmp(vis.items[1].detail_name, "archive") == 0);
    assert(!vis.opt[2] && strcmp(vis.items[2].detail_name, "crypto") == 0);
    assert(vis.opt[3]  && strcmp(vis.items[3].detail_name, "frontlight") == 0);

    /* svc_bind parity: v1 rejected with VERSION when only v2 exists */
    uint16_t sid = 0u;
    assert(cart_bind_service(host, "reader", 1u, &sid) == CART_ERR_VERSION);
    assert(cart_bind_service(host, "reader", 2u, &sid) == CART_OK && sid == 7u);

    /* Register reader v1, archive v1, crypto v1 -> only optional frontlight missing -> PASS! */
    static const cart_service_t extra[] = {
        {.name = "reader", .version = 1u}, {.name = "archive", .version = 1u}, {.name = "crypto", .version = 1u}
    };
    for (size_t i = 0; i < 3u; ++i) assert(cart_register_service(host, &extra[i], NULL) == CART_OK);

    memset(&vis, 0, sizeof(vis));
    assert(cart_host_check_manifest(host, "weread", &wr, false, &first, t10_visitor, &vis, &grant) == CART_OK);
    assert(first.reason == CART_PF_OK && grant == 3u * MIB);
    assert(vis.count == 1u && vis.opt[0] && strcmp(vis.items[0].detail_name, "frontlight") == 0);

    /* Policy denial for target */
    auth.deny_reader_for_weread = true;
    assert(cart_host_check_manifest(host, "weread", &wr, false, &first, NULL, NULL, &grant) == CART_ERR_DENIED);
    assert(first.reason == CART_PF_SVC_DENIED && grant == 0u);
    auth.deny_reader_for_weread = false;

    /* Invalid manifest stops traversal immediately without calling authorize_svc */
    auth.auth_calls = 0u;
    memset(&vis, 0, sizeof(vis));
    assert(cart_host_check_manifest(host, "weread", &wr, true, &first, t10_visitor, &vis, &grant) == CART_ERR_INVALID);
    assert(first.reason == CART_PF_MANIFEST_INVALID && vis.count == 1u && auth.auth_calls == 0u); /* XIP with image_bytes > 0 */

    /* Non-XIP with image_bytes == 0 is invalid */
    wr.image_bytes = 0u;
    assert(cart_host_check_manifest(host, "weread", &wr, false, &first, NULL, NULL, NULL) == CART_ERR_INVALID);

    assert(cart_host_destroy(host) == CART_OK);

    /* Non-XIP image limit exact boundary: == cap passes, +1 fails */
    g_cfg.max_app_image_bytes = 128u * KIB;
    host = cart_host_create(&g_cfg);
    assert(host != NULL);
    for (size_t i = 0; i < sizeof(svcs) / sizeof(svcs[0]); ++i) assert(cart_register_service(host, &svcs[i], NULL) == CART_OK);
    for (size_t i = 0; i < 3u; ++i) assert(cart_register_service(host, &extra[i], NULL) == CART_OK);
    wr.image_bytes = 128u * KIB;
    assert(cart_host_check_manifest(host, "weread", &wr, false, &first, NULL, NULL, NULL) == CART_OK);
    wr.image_bytes = 128u * KIB + 1u;
    assert(cart_host_check_manifest(host, "weread", &wr, false, &first, NULL, NULL, NULL) == CART_ERR_NOMEM);
    assert(first.reason == CART_PF_IMAGE_EXCEEDED);

    assert(cart_host_destroy(host) == CART_OK);

    /* R3-6: Native image occupancy must be 0. Copied bytes never count as native code. */
    cfg_only_runner(&g_cfg, &g_runner, CART_ARCH_NATIVE);
    g_cfg.max_app_image_bytes = 128u * KIB;
    host = cart_host_create(&g_cfg);
    assert(host != NULL);
    static cart_manifest_t native_m;
    memset(&native_m, 0, sizeof(native_m));
    strcpy(native_m.id, "native_app");
    native_m.abi_ver = 1u;
    native_m.arch = CART_ARCH_NATIVE;
    native_m.ram_bytes = 65536u;
    native_m.image_bytes = 0u;
    assert(cart_host_check_manifest(host, "native_app", &native_m, true, &first, NULL, NULL, NULL) == CART_OK);
    assert(cart_host_check_manifest(host, "native_app", &native_m, false, &first, NULL, NULL, NULL) == CART_ERR_INVALID);
    assert(first.reason == CART_PF_MANIFEST_INVALID);
    native_m.image_bytes = 4u;
    assert(cart_host_check_manifest(host, "native_app", &native_m, true, &first, NULL, NULL, NULL) == CART_ERR_INVALID);
    assert(first.reason == CART_PF_MANIFEST_INVALID);
    assert(cart_host_check_manifest(host, "native_app", &native_m, false, &first, NULL, NULL, NULL) == CART_ERR_INVALID);
    assert(first.reason == CART_PF_MANIFEST_INVALID);

    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);
}

/* =========================================================================
 * T11: Launcher Home vs Fallback + R2-1 Pending Dropped on Slice Exit/Fault/Shutdown
 * ========================================================================= */
typedef struct {
    cart_step_status_t slice2_outcome;
    bool               trigger_shutdown;
    bool               fault_fallback;
} t11_ctx_t;

static cart_step_status_t t11_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                   const cart_guest_ops_t *ops, const cart_event_t *ev,
                                   uint32_t insn, uint64_t dl)
{
    (void)insn; (void)dl;
    t11_ctx_t *c = (t11_ctx_t *)ctx;
    if (r->loaded_image == g_img_fb && c->fault_fallback) return CART_STEP_FAULT;
    if (!ev) return c->slice2_outcome;
    if (ev->type == CART_EV_UI) {
        assert(ops->launch_app(host, "appB", NULL, 0u) == CART_OK);
        return CART_STEP_BUDGET_HIT;
    }
    return CART_STEP_WAITING;
}

static void run_t11_subcase(int kind) /* 0=fault->fb, 1=exit->home, 2=shutdown->none */
{
    env_init(&g_env);
    t11_ctx_t ctx = {.slice2_outcome = (kind == 0) ? CART_STEP_FAULT : CART_STEP_EXITED};
    mock_runner_init(&g_runner, t11_step, &ctx);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
    mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);

    assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(g_runner.loaded_image == g_img_a);

    /* Pump 1: A starts launch_app(B) and yields BUDGET_HIT -> RUNNING_SLICE */
    static cart_event_t ui_ev;
    ui_ev = (cart_event_t){.type = CART_EV_UI, .target_app_gen = cart_host_app_gen(host)};
    assert(cart_post_event(host, &ui_ev) == CART_OK);
    cart_host_pump(host, 50000u, 4000u);

    if (kind == 2) {
        /* Let B complete preflight into pending (keep A in RUNNING_SLICE by returning BUDGET_HIT) */
        ctx.slice2_outcome = CART_STEP_BUDGET_HIT;
        cart_host_pump(host, 50000u, 4000u);
        cart_host_shutdown(host);
        const cart_pump_result_t r = cart_host_pump(host, 50000u, 4000u);
        assert(r.stop_reason == CART_STOP_SHUTDOWN && !r.needs_more);
    } else {
        /* Pump 2: B passes preflight -> moves into pending; A resumes slice and faults/exits! */
        cart_host_pump(host, 50000u, 4000u);
        pump_until_running(host, 16u);
        assert(g_runner.loaded_image == ((kind == 0) ? g_img_fb : g_img_home));
    }

    /* Assert B was released EXACTLY ONCE with NULL buf and NEVER started body! */
    uint32_t b_releases = 0u;
    for (uint32_t i = 0; i < g_loader.release_count; ++i) {
        if (strcmp(g_loader.releases[i].app_id, "appB") == 0) {
            ++b_releases;
            assert(g_loader.releases[i].buf == NULL && !g_loader.releases[i].body_was_started);
        }
    }
    assert(b_releases == 1u);

    if (kind == 0) {
        /* Fallback itself faulting -> CART_STOP_FALLBACK_FAILED without retry loop */
        ctx.fault_fallback = true;
        const uint32_t loads_before = g_runner.load_calls;
        ui_ev = (cart_event_t){.type = CART_EV_KEY, .target_app_gen = cart_host_app_gen(host)};
        assert(cart_post_event(host, &ui_ev) == CART_OK);
        const cart_pump_result_t r = cart_host_pump(host, 50000u, 4000u);
        assert(r.stop_reason == CART_STOP_FALLBACK_FAILED && !r.needs_more);
        assert(cart_host_pump(host, 50000u, 4000u).stop_reason == CART_STOP_FALLBACK_FAILED);
        assert(g_runner.load_calls == loads_before);
    }

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    assert(mock_loader_live_count(&g_loader) == 0u);
    assert(g_loader.double_release_errors == 0u && g_loader.bad_buf_errors == 0u);
    env_destroy(&g_env);
}

static void test_t11_launcher_and_pending_drop(void)
{
    run_t11_subcase(0);
    run_t11_subcase(1);
    run_t11_subcase(2);
}

/* =========================================================================
 * T12: Single-App Mode Lifecycle & Stop Reasons
 * ========================================================================= */
typedef struct {
    cart_step_status_t next_status;
    cart_err_t         guest_switch_err;
} t12_ctx_t;

static cart_step_status_t t12_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                   const cart_guest_ops_t *ops, const cart_event_t *ev,
                                   uint32_t insn, uint64_t dl)
{
    (void)r; (void)insn; (void)dl;
    t12_ctx_t *c = (t12_ctx_t *)ctx;
    if (ev && ev->type == CART_EV_UI) {
        c->guest_switch_err = ops->launch_app(host, "appB", NULL, 0u);
        return CART_STEP_WAITING;
    }
    if (ev && ev->type == CART_EV_KEY) return c->next_status;
    return CART_STEP_WAITING;
}

static void test_t12_single_app_mode(void)
{
    const cart_stop_reason_t expected[4] = {
        CART_STOP_APP_EXITED, CART_STOP_APP_FAULT,
        CART_STOP_PREFLIGHT_FAILED, CART_STOP_LOAD_FAILED
    };
    for (int sc = 0; sc < 4; ++sc) {
        env_init(&g_env);
        t12_ctx_t ctx = {.next_status = (sc == 0) ? CART_STEP_EXITED : CART_STEP_FAULT};
        mock_runner_init(&g_runner, t12_step, &ctx);
        mock_loader_init(&g_loader, env_now_us, &g_env);
        mock_app_entry_t *a = mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
        if (sc == 2) a->manifest.abi_ver = 99u;
        if (sc == 3) a->body_err = CART_ERR_IO;
        mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);

        init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
        g_cfg.mode = CART_HOST_MODE_SINGLE_APP;
        g_cfg.home_app_id = NULL;
        g_cfg.fallback_app_id = NULL;
        cart_host_t *host = cart_host_create(&g_cfg);
        assert(host != NULL);

        assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
        assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_ERR_DENIED);
        pump_until_running(host, 16u);

        if (sc < 2) {
            const uint32_t gen = cart_host_app_gen(host);
            assert(post_ev(host, CART_EV_UI, 0u, gen, 0u, 0u, 0) == CART_OK);
            pump_until_running(host, 8u);
            assert(ctx.guest_switch_err == CART_ERR_DENIED);

            assert(post_ev(host, CART_EV_KEY, 0u, gen, 0u, 0u, 0) == CART_OK);
            const cart_pump_result_t r = cart_host_pump(host, 50000u, 4000u);
            assert(r.stop_reason == expected[sc] && !r.needs_more);
        } else {
            const cart_pump_result_t r = cart_host_pump(host, 50000u, 4000u);
            assert(r.stop_reason == expected[sc] && !r.needs_more);
            if (sc == 2) {
                assert(cart_host_last_preflight_diag(host)->reason == CART_PF_ABI_MISMATCH);
            }
        }
        cart_host_shutdown(host);
        assert(cart_host_destroy(host) == CART_OK);
        env_destroy(&g_env);
    }

    /* R3-3: single-app cold start stops when the first inspect is rejected. */
    env_init(&g_env);
    mock_runner_init(&g_runner, NULL, NULL);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_app_entry_t *a = mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
    a->begin_inspect_err = CART_ERR_IO;
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.mode = CART_HOST_MODE_SINGLE_APP;
    g_cfg.home_app_id = NULL;
    g_cfg.fallback_app_id = NULL;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_host_start(host, "appA", NULL, 0u) == CART_ERR_IO);
    assert(g_loader.release_count == 0u);
    const cart_pump_result_t stopped = cart_host_pump(host, 50000u, 4000u);
    assert(stopped.stop_reason == CART_STOP_PREFLIGHT_FAILED && !stopped.needs_more);
    assert(g_loader.release_count == 0u);
    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    assert(g_loader.release_count == 0u);
    env_destroy(&g_env);

    /* R4-2: a stale inspect diagnostic must not turn a later argument error
     * into CART_STOP_PREFLIGHT_FAILED. After the arguments are fixed, start succeeds. */
    env_init(&g_env);
    mock_runner_init(&g_runner, NULL, NULL);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_app_entry_t *bad = mock_loader_add_app(&g_loader, "bad", g_img_a, sizeof(g_img_a), true);
    bad->begin_inspect_err = CART_ERR_INVALID;
    mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.mode = CART_HOST_MODE_SINGLE_APP;
    g_cfg.home_app_id = NULL;
    g_cfg.fallback_app_id = NULL;
    host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_host_request_switch(host, "bad", NULL, 0u) == CART_ERR_INVALID);
    const uint32_t inspects = g_loader.begin_inspect_calls;
    const cart_pump_result_t idle = cart_host_pump(host, 50000u, 4000u);
    assert(idle.stop_reason == CART_STOP_NONE);
    assert(cart_host_start(host, "appA", NULL, 1u) == CART_ERR_INVALID);
    assert(g_loader.begin_inspect_calls == inspects);
    const cart_pump_result_t after_bad = cart_host_pump(host, 50000u, 4000u);
    assert(after_bad.stop_reason == CART_STOP_NONE);
    assert(cart_host_start(host, "appA", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(g_runner.loaded_image == g_img_a);
    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);
}
typedef struct {
    test_env_t        *env;
    cart_step_status_t pause_ret;
    uint64_t           pause_consume_us;
    uint32_t           grants[8];
    uint64_t           deadlines[8];
    uint64_t           step_us[8];
    uint32_t           pause_steps;
} t13_ctx_t;

static cart_step_status_t t13_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                   const cart_guest_ops_t *ops, const cart_event_t *ev,
                                   uint32_t insn, uint64_t dl)
{
    (void)host; (void)ops;
    t13_ctx_t *c = (t13_ctx_t *)ctx;
    if (r->loaded_image == g_img_a &&
        ((ev && ev->type == CART_EV_APP_PAUSE) || (!ev && c->pause_steps > 0u))) {
        assert(c->pause_steps < 8u);
        c->grants[c->pause_steps] = insn;
        c->deadlines[c->pause_steps] = dl;
        c->step_us[c->pause_steps] = env_now_us(c->env);
        ++c->pause_steps;
        env_advance_us(c->env, c->pause_consume_us);
        return c->pause_ret;
    }
    return CART_STEP_WAITING;
}

static cart_host_t *t13_boot_and_request_b(t13_ctx_t *ctx, uint32_t insns, uint32_t wall_ms)
{
    env_init(&g_env);
    g_env.now_us = 10000u;
    *ctx = (t13_ctx_t){
        .env = &g_env, .pause_ret = CART_STEP_BUDGET_HIT, .pause_consume_us = 1000u
    };
    mock_runner_init(&g_runner, t13_step, ctx);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
    mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.pause_budget_insns = insns;
    g_cfg.pause_wall_timeout_ms = wall_ms;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(g_runner.loaded_image == g_img_a);
    mock_runner_clear_log(&g_runner);
    assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);
    return host;
}

static void t13_pump_until_b(cart_host_t *host, uint32_t insns, uint32_t gap_us)
{
    for (int i = 0; i < 16; ++i) {
        const cart_pump_result_t r = cart_host_pump(host, insns, 0u);
        if (!r.needs_more && !r.waiting_load) break;
        env_advance_us(&g_env, gap_us);
    }
    assert(g_runner.loaded_image == g_img_b);
    assert(count_logged(&g_runner, CART_EV_APP_START) == 1u);
}

static void t13_teardown(cart_host_t *host)
{
    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);
}

/* R3-2: the PAUSE wall starts at its first step, not at the switch decision. */
static void t13_pause_wall_starts_at_first_step(void)
{
    static t13_ctx_t ctx;
    static const uint32_t gaps_us[] = {16000u, 30000u, 33000u};
    for (size_t i = 0; i < sizeof(gaps_us) / sizeof(gaps_us[0]); ++i) {
        cart_host_t *host = t13_boot_and_request_b(&ctx, 20000u, 30u);
        t13_pump_until_b(host, 1000u, gaps_us[i]);

        assert(count_logged(&g_runner, CART_EV_APP_PAUSE) == 1u);
        assert(ctx.step_us[0] == 10000u + gaps_us[i]);
        assert(ctx.deadlines[0] == ctx.step_us[0] + 30000u);
        /* 16 ms apart only the slice at +17 ms fits, still under the first deadline. */
        assert(ctx.pause_steps == ((gaps_us[i] == 16000u) ? 2u : 1u));
        if (ctx.pause_steps == 2u) assert(ctx.deadlines[1] == ctx.deadlines[0]);
        t13_teardown(host);
    }

    /* A pump that expires before the first step must not start the wall either. */
    cart_host_t *host = t13_boot_and_request_b(&ctx, 20000u, 30u);
    cart_host_pump(host, 1000u, 0u); /* preflight passes, PAUSING */
    static const uint32_t late[] = {0u, 4000u};
    g_env.script_base_us = g_env.now_us;
    g_env.script = late;
    g_env.script_left = 2u;
    const cart_pump_result_t r = cart_host_pump(host, 1000u, 4000u);
    assert(!r.did_work && r.needs_more && ctx.pause_steps == 0u);
    env_advance_us(&g_env, 33000u);
    t13_pump_until_b(host, 1000u, 16000u);
    assert(count_logged(&g_runner, CART_EV_APP_PAUSE) == 1u);
    assert(ctx.deadlines[0] == ctx.step_us[0] + 30000u);
    t13_teardown(host);

    /* Zero wall: no deadline however slow the pumps are, gas alone ends PAUSE. */
    host = t13_boot_and_request_b(&ctx, 3000u, 0u);
    t13_pump_until_b(host, 1000u, 33000u);
    assert(ctx.pause_steps == 3u && ctx.deadlines[0] == 0u && ctx.deadlines[2] == 0u);
    t13_teardown(host);

    /* Zero gas: unload without any PAUSE. */
    host = t13_boot_and_request_b(&ctx, 0u, 30u);
    t13_pump_until_b(host, 1000u, 16000u);
    assert(ctx.pause_steps == 0u && count_logged(&g_runner, CART_EV_APP_PAUSE) == 0u);
    t13_teardown(host);
}

static void test_t13_pause_budget_and_wall(void)
{
    /* 0=gas 8000/8000/4000 + max_time_us==0, 1=wall expiry, 2=fault, 3=exit -> ALL continue to B! */
    for (int sc = 0; sc < 4; ++sc) {
        env_init(&g_env);
        g_env.now_us = 10000u;
        static t13_ctx_t ctx;
        ctx = (t13_ctx_t){
            .env              = &g_env,
            .pause_ret        = (sc == 2) ? CART_STEP_FAULT
                                          : ((sc == 3) ? CART_STEP_EXITED : CART_STEP_BUDGET_HIT),
            .pause_consume_us = (sc == 1) ? 35000u : 1000u
        };
        mock_runner_init(&g_runner, t13_step, &ctx);
        mock_loader_init(&g_loader, env_now_us, &g_env);
        mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
        mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);
        mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

        init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
        g_cfg.pause_budget_insns = 20000u;
        g_cfg.pause_wall_timeout_ms = 30u;
        cart_host_t *host = cart_host_create(&g_cfg);
        assert(host != NULL);

        assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
        pump_until_running(host, 16u);
        assert(g_runner.loaded_image == g_img_a);

        assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);
        /* Pass max_time_us == 0 to prove PAUSE wall deadline still stays active! */
        for (int i = 0; i < 16; ++i) {
            const cart_pump_result_t r = cart_host_pump(host, 8000u, 0u);
            if (!r.needs_more && !r.waiting_load) break;
        }
        assert(g_runner.loaded_image == g_img_b); /* NEVER fell back! */
        assert(ctx.deadlines[0] == 10000u + 30000u);
        if (sc == 0) {
            assert(ctx.pause_steps == 3u);
            assert(ctx.grants[0] == 8000u && ctx.grants[1] == 8000u && ctx.grants[2] == 4000u);
        } else {
            assert(ctx.pause_steps == 1u);
        }

        cart_host_shutdown(host);
        assert(cart_host_destroy(host) == CART_OK);
        env_destroy(&g_env);
    }

    t13_pause_wall_starts_at_first_step();
}

/* =========================================================================
 * T14: Two-Phase Multithreaded Shutdown (ASan/UBSan & TSan) + R2-3
 * ========================================================================= */
typedef struct {
    cart_host_t      *host;
    uint32_t          gen;
    uint32_t          req_id;
    cart_mem_ticket_t ticket;
    cart_mem_ticket_t background_ticket;
    cart_mem_ticket_t cache_ticket;
    uint32_t          cache_freed;
    pthread_mutex_t   mu;
    pthread_cond_t    cv;
    bool              in_worker;
    bool              release;
    uint32_t          doc_refs;
    uint32_t          doc_freed;
    uint32_t          surf_freed;
} t14_mt_t;

static void t14_doc_dtor(void *ptr, void *ctx)
{
    (void)ptr;
    t14_mt_t *m = (t14_mt_t *)ctx;
    pthread_mutex_lock(&m->mu);
    if (--m->doc_refs == 0u) ++m->doc_freed;
    pthread_mutex_unlock(&m->mu);
}

static void t14_surf_dtor(void *ptr, void *ctx)
{
    (void)ptr;
    t14_mt_t *m = (t14_mt_t *)ctx;
    pthread_mutex_lock(&m->mu);
    ++m->surf_freed;
    pthread_mutex_unlock(&m->mu);
}

/* SYSTEM cache: storage and ticket live until the handle is reaped by destroy. */
static void t14_cache_dtor(void *ptr, void *ctx)
{
    t14_mt_t *m = (t14_mt_t *)ctx;
    env_free(&g_env, ptr);
    assert(cart_mem_release(cart_host_memory(m->host), m->cache_ticket) == CART_OK);
    ++m->cache_freed;
}

static void *t14_spam_worker(void *arg)
{
    t14_mt_t *m = (t14_mt_t *)arg;
    for (uint32_t i = 0; i < 64u; ++i) {
        const cart_event_t ev = {
            .type = CART_EV_SERVICE, .source_svc_id = 1u,
            .target_app_gen = m->gen, .coalesce_key = 1u, .arg1 = (int32_t)i
        };
        (void)cart_post_event(m->host, &ev);
    }
    return NULL;
}

static void *t14_doc_worker(void *arg)
{
    t14_mt_t *m = (t14_mt_t *)arg;
    pthread_mutex_lock(&m->mu);
    m->in_worker = true;
    pthread_cond_broadcast(&m->cv);
    while (!m->release) pthread_cond_wait(&m->cv, &m->mu);
    pthread_mutex_unlock(&m->mu);

    static uint8_t surf = 1;
    const cart_async_resource_t res = {CART_TYPE_SURFACE, &surf, t14_surf_dtor, m};
    assert(cart_complete_async(m->host, m->gen, m->req_id, CART_OK, NULL, 0u, &res) == CART_ERR_STALE);
    assert(cart_mem_release(cart_host_memory(m->host), m->ticket) == CART_OK);
    assert(cart_mem_release(cart_host_memory(m->host), m->background_ticket) == CART_OK);

    pthread_mutex_lock(&m->mu);
    if (--m->doc_refs == 0u) ++m->doc_freed;
    pthread_mutex_unlock(&m->mu);
    return NULL;
}

static cart_step_status_t t14_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                   const cart_guest_ops_t *ops, const cart_event_t *ev,
                                   uint32_t insn, uint64_t dl)
{
    (void)r; (void)insn; (void)dl;
    t14_mt_t *m = (t14_mt_t *)ctx;
    if (ev && ev->type == CART_EV_UI) {
        assert(ops->svc_start(host, 1u, 1u, NULL, 0u, &m->req_id) == CART_OK);
    }
    return CART_STEP_WAITING;
}

static void test_t14_multithread_shutdown(void)
{
    env_init(&g_env);
    static t14_mt_t m;
    memset(&m, 0, sizeof(m));
    assert(pthread_mutex_init(&m.mu, NULL) == 0);
    assert(pthread_cond_init(&m.cv, NULL) == 0);

    mock_runner_init(&g_runner, t14_step, &m);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_app_entry_t *slow_b = mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);
    slow_b->inspect_delay_polls = 100u; /* stays pending during shutdown */
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    static const cart_service_t svc = {
        .name = "reader", .version = 1u,
        .memory = {.max_app_bytes = UINT32_MAX, .allow_system = true, .allow_background = true},
        .call_async = t06_noop_async
    };
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_register_service(host, &svc, NULL) == CART_OK);

    assert(cart_host_request_switch(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    m.host = host;
    m.gen = cart_host_app_gen(host);

    /* Pin doc handle + reserve memory ticket + start async job + start pending inspect */
    static int doc = 7;
    m.doc_refs = 2u; /* 1 for handle, 1 for worker */
    const cart_handle_t hdoc = cart_handle_create(host, CART_TYPE_USER + 1u, CART_SCOPE_APP,
                                                  &doc, t14_doc_dtor, &m);
    assert(hdoc != CART_HANDLE_INVALID);
    const cart_mem_account_t acc = {m.gen, 1u, CART_MEM_APP};
    assert(cart_mem_reserve(cart_host_memory(host), acc, 4096u, &m.ticket) == CART_OK);
    assert(cart_mem_commit(cart_host_memory(host), m.ticket, 4096u) == CART_OK);
    const cart_mem_account_t bg_acc = {0u, 1u, CART_MEM_BACKGROUND};
    assert(cart_mem_reserve(cart_host_memory(host), bg_acc, 1024u, &m.background_ticket) == CART_OK);
    const cart_mem_account_t sys_acc = {0u, 1u, CART_MEM_SYSTEM};
    assert(cart_mem_reserve(cart_host_memory(host), sys_acc, 2048u, &m.cache_ticket) == CART_OK);
    void *cache = env_alloc(&g_env, 2048u);
    assert(cache != NULL);
    assert(cart_mem_commit(cart_host_memory(host), m.cache_ticket, 2048u) == CART_OK);
    assert(cart_handle_create(host, CART_TYPE_USER + 2u, CART_SCOPE_SYSTEM, cache,
                              t14_cache_dtor, &m) != CART_HANDLE_INVALID);

    assert(post_ev(host, CART_EV_UI, 0u, m.gen, 0u, 0u, 0) == CART_OK);
    pump_until_running(host, 8u);
    assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);

    pthread_t th_doc, th_spam[3];
    assert(pthread_create(&th_doc, NULL, t14_doc_worker, &m) == 0);
    pthread_mutex_lock(&m.mu);
    while (!m.in_worker) pthread_cond_wait(&m.cv, &m.mu);
    pthread_mutex_unlock(&m.mu);
    for (int i = 0; i < 3; ++i) assert(pthread_create(&th_spam[i], NULL, t14_spam_worker, &m) == 0);

    /* Phase 1: shutdown while workers & loader are active */
    cart_host_shutdown(host);
    assert(cart_handle_get(host, hdoc, CART_TYPE_USER + 1u) == NULL);
    assert(post_ev(host, CART_EV_UI, 0u, m.gen, 0u, 0u, 0) == CART_ERR_STALE);

    /* Unblock doc worker and join ALL producers BEFORE destroy */
    pthread_mutex_lock(&m.mu);
    m.release = true;
    pthread_cond_broadcast(&m.cv);
    pthread_mutex_unlock(&m.mu);
    assert(pthread_join(th_doc, NULL) == 0);
    for (int i = 0; i < 3; ++i) assert(pthread_join(th_spam[i], NULL) == 0);

    assert(m.doc_freed == 1u && m.surf_freed == 1u);
    cart_mem_stats_t ms;
    assert(cart_mem_snapshot(cart_host_memory(host), &ms) == CART_OK);
    assert(ms.app_pool.reserved_bytes == 0u && ms.app_pool.committed_bytes == 0u);
    assert(ms.background.reserved_bytes == 0u && ms.background.committed_bytes == 0u);
    assert(ms.system.reserved_bytes == 0u && ms.system.committed_bytes == 2048u);
    assert(m.cache_freed == 0u);

    /* Phase 2: destroy reaps the SYSTEM cache first, so its pool check passes
     * and every Core allocation is returned. */
    assert(cart_host_destroy(host) == CART_OK);
    assert(m.cache_freed == 1u && g_env.live_bytes == 0u);
    assert(mock_loader_live_count(&g_loader) == 0u);
    assert(pthread_mutex_destroy(&m.mu) == 0);
    assert(pthread_cond_destroy(&m.cv) == 0);
    env_destroy(&g_env);
}

/* A ticket left in any pool, reserved or committed, must keep the ledger alive. */
static void test_t14_destroy_with_live_ticket(void)
{
    assert(cart_host_destroy(NULL) == CART_ERR_INVALID);
    static const cart_service_t svc = {
        .name = "reader", .version = 1u,
        .memory = {.max_app_bytes = UINT32_MAX, .allow_system = true, .allow_background = true}
    };
    static const cart_mem_pool_t pools[] = {CART_MEM_APP, CART_MEM_SYSTEM, CART_MEM_BACKGROUND};

    for (unsigned i = 0; i < 6u; ++i) {
        const cart_mem_pool_t pool = pools[i / 2u];
        const bool committed = (i % 2u) != 0u;
        env_init(&g_env);
        mock_runner_init(&g_runner, NULL, NULL);
        mock_loader_init(&g_loader, env_now_us, &g_env);
        mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
        mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);
        init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
        cart_host_t *host = cart_host_create(&g_cfg);
        assert(host != NULL);
        assert(cart_register_service(host, &svc, NULL) == CART_OK);
        assert(cart_host_request_switch(host, "home", NULL, 0u) == CART_OK);
        pump_until_running(host, 16u);

        const cart_mem_account_t acc = {
            (pool == CART_MEM_APP) ? cart_host_app_gen(host) : 0u, 1u, pool
        };
        cart_mem_ticket_t ticket = 0u;
        assert(cart_mem_reserve(cart_host_memory(host), acc, 64u, &ticket) == CART_OK);
        if (committed) assert(cart_mem_commit(cart_host_memory(host), ticket, 64u) == CART_OK);
        test_obj_t obj = {.tag = 14};
        assert(cart_handle_create(host, CART_TYPE_USER + 1u, CART_SCOPE_SYSTEM, &obj,
                                  obj_dtor, NULL) != CART_HANDLE_INVALID);

        cart_host_shutdown(host);
        const size_t core_bytes = g_env.live_bytes;
        const uint32_t frees = g_env.free_calls;
        assert(cart_host_destroy(host) == CART_ERR_BUSY);
        assert(obj.dtor_calls == 1u); /* SYSTEM handles are reaped either way */
        assert(g_env.live_bytes == core_bytes && g_env.free_calls == frees);

        /* Late settlement is still safe, after which destroy completes. */
        assert(cart_mem_release(cart_host_memory(host), ticket) == CART_OK);
        assert(cart_host_destroy(host) == CART_OK);
        assert(obj.dtor_calls == 1u && g_env.live_bytes == 0u);
        env_destroy(&g_env);
    }
}

/* =========================================================================
 * T18-T21 Host Integration: START Grant Delivery & Draining Activation BUSY
 * ========================================================================= */
typedef struct {
    uint32_t last_start_grant;
    uint16_t last_start_len;
    uint8_t  last_start_args[64];
} t_mem_host_t;

static cart_step_status_t t_mem_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                     const cart_guest_ops_t *ops, const cart_event_t *ev,
                                     uint32_t insn, uint64_t dl)
{
    (void)r; (void)host; (void)ops; (void)insn; (void)dl;
    t_mem_host_t *m = (t_mem_host_t *)ctx;
    if (ev && ev->type == CART_EV_APP_START) {
        m->last_start_grant = ev->arg0;
        m->last_start_len = ev->payload_len;
        memcpy(m->last_start_args, ev->payload, ev->payload_len);
    }
    return CART_STEP_WAITING;
}

static void test_t18_21_host_memory_integration(void)
{
    env_init(&g_env);
    static t_mem_host_t mh;
    memset(&mh, 0, sizeof(mh));
    mock_runner_init(&g_runner, t_mem_step, &mh);
    mock_loader_init(&g_loader, env_now_us, &g_env);

    mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
    mock_app_entry_t *b = mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), false);
    b->manifest.resources = (cart_resource_req_t){31u, 100u};
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    static const cart_service_t svc = {
        .name = "reader", .version = 1u, .memory = {.max_app_bytes = UINT32_MAX}
    };
    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    cfg_only_runner(&g_cfg, &g_runner, CART_ARCH_RV32IM);
    loader_use_rv32im(&g_loader);
    g_cfg.home_app_id = "fallback";
    g_cfg.memory = (cart_mem_profile_t){100u, 100u, 128u, 32u};
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_register_service(host, &svc, NULL) == CART_OK);

    /* Boot appA (grant = 100 B) and reserve 70 B that stays draining across switch */
    uint8_t args[64];
    memset(args, 0x33, sizeof(args));
    assert(cart_host_request_switch(host, "appA", args, sizeof(args)) == CART_OK);
    pump_until_running(host, 16u);
    assert(mh.last_start_grant == 100u && mh.last_start_len == 64u && mh.last_start_args[63] == 0x33);

    cart_mem_ticket_t drain_t = 0u;
    const cart_mem_account_t acc_a = {cart_host_app_gen(host), 1u, CART_MEM_APP};
    assert(cart_mem_reserve(cart_host_memory(host), acc_a, 70u, &drain_t) == CART_OK);

    /* Switch to appB (min = 31 B, available = 30 B): preflight passes, activation BUSY -> unload & fallback! */
    assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);
    pump_until_running(host, 24u);
    assert(g_runner.loaded_image == g_img_fb);
    assert(mh.last_start_grant == 30u); /* fallback (min = 0) gets clamped residual 30 B! */

    /* Once draining ticket is released, appB is NOT permanently disabled and launches with full 100 B! */
    assert(cart_mem_release(cart_host_memory(host), drain_t) == CART_OK);
    assert(cart_host_request_switch(host, "appB", args, sizeof(args)) == CART_OK);
    pump_until_running(host, 16u);
    assert(g_runner.loaded_image == g_img_b);
    assert(mh.last_start_grant == 100u && mh.last_start_len == 64u && mh.last_start_args[0] == 0x33);

    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    assert(mock_loader_live_count(&g_loader) == 0u);
    assert(g_loader.double_release_errors == 0u && g_loader.bad_buf_errors == 0u);
    env_destroy(&g_env);
}

/* =========================================================================
 * T19-T21 via svc_start: every back-out point returns tickets, input refs and
 * the only completion slot. The service follows design §4.3/§4.6: reserve,
 * allocate, commit, pin inputs, enqueue.
 * ========================================================================= */
#define T20_MAGIC    0x50414745u
#define T20_OUT_MAX  256u
#define T20_TYPE_DOC ((uint16_t)(CART_TYPE_USER + 20u))
#define T20_TYPE_OUT ((uint16_t)(CART_TYPE_USER + 21u))

typedef struct {
    uint32_t magic;
    uint32_t out_bytes;
} t20_req_t;

#define T20_IN_BYTES ((uint32_t)sizeof(t20_req_t))

typedef struct {
    cart_mem_ticket_t ticket; /* travels with the storage it pays for */
} t20_out_t;

typedef struct {
    uint32_t          app_gen;
    uint32_t          req_id;
    t20_req_t        *input;
    cart_mem_ticket_t input_ticket;
    t20_out_t        *output;
    cart_mem_ticket_t output_ticket;
    bool              holds_doc;
} t20_job_t;

typedef struct {
    cart_host_t    *host;
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    cart_handle_t   doc_handle;
    uint32_t        doc_refs;
    uint32_t        doc_freed;
    uint32_t        out_freed;
    uint32_t        async_calls;

    t20_job_t queue[1];
    uint32_t  queue_len;
    uint32_t  queue_cap;
    bool      running;
    bool      release_worker;
    bool      cancel_running;
    cart_err_t complete_rc;

    /* What the service held when it backed out, sampled before undoing. */
    cart_mem_stats_t held;
    uint32_t         held_refs;
} t20_svc_t;

static uint32_t t20_refs(t20_svc_t *s)
{
    pthread_mutex_lock(&s->mu);
    const uint32_t refs = s->doc_refs;
    pthread_mutex_unlock(&s->mu);
    return refs;
}

static void t20_doc_drop(t20_svc_t *s)
{
    pthread_mutex_lock(&s->mu);
    assert(s->doc_refs > 0u);
    if (--s->doc_refs == 0u) ++s->doc_freed;
    pthread_mutex_unlock(&s->mu);
}

static void t20_doc_dtor(void *ptr, void *ctx)
{
    (void)ptr;
    t20_doc_drop((t20_svc_t *)ctx);
}

static void t20_open_doc(t20_svc_t *s)
{
    static int doc = 20;
    s->doc_refs = 1u;
    s->doc_freed = 0u;
    s->doc_handle = cart_handle_create(s->host, T20_TYPE_DOC, CART_SCOPE_APP, &doc, t20_doc_dtor, s);
    assert(s->doc_handle != CART_HANDLE_INVALID);
}

static void t20_out_dtor(void *ptr, void *ctx)
{
    t20_svc_t *s = (t20_svc_t *)ctx;
    const cart_mem_ticket_t ticket = ((t20_out_t *)ptr)->ticket;
    env_free(&g_env, ptr);
    assert(cart_mem_release(cart_host_memory(s->host), ticket) == CART_OK);
    pthread_mutex_lock(&s->mu);
    ++s->out_freed;
    pthread_mutex_unlock(&s->mu);
}

static void t20_drop_input(t20_svc_t *s, t20_job_t *j)
{
    env_free(&g_env, j->input);
    if (j->input_ticket) {
        assert(cart_mem_release(cart_host_memory(s->host), j->input_ticket) == CART_OK);
    }
    if (j->holds_doc) t20_doc_drop(s);
}

static cart_err_t t20_back_out(t20_svc_t *s, t20_job_t *j, cart_err_t err)
{
    assert(cart_mem_snapshot(cart_host_memory(s->host), &s->held) == CART_OK);
    s->held_refs = t20_refs(s);

    t20_drop_input(s, j);
    env_free(&g_env, j->output);
    if (j->output_ticket) {
        assert(cart_mem_release(cart_host_memory(s->host), j->output_ticket) == CART_OK);
    }
    return err;
}

static cart_err_t t20_call_async(void *ctx, cart_host_t *host, cart_mem_account_t account,
                                 uint32_t req_id, uint16_t op, const uint8_t *req, size_t req_len)
{
    (void)op;
    t20_svc_t *s = (t20_svc_t *)ctx;
    cart_mem_ledger_t *mem = cart_host_memory(host);
    ++s->async_calls;

    t20_req_t wire;
    if (req_len != sizeof(wire)) return CART_ERR_INVALID;
    memcpy(&wire, req, sizeof(wire));
    if (wire.out_bytes < sizeof(t20_out_t)) return CART_ERR_INVALID;
    if (!cart_handle_get(host, s->doc_handle, T20_TYPE_DOC)) return CART_ERR_NOT_FOUND;

    t20_job_t job = {.app_gen = account.app_gen, .req_id = req_id};
    cart_err_t err = cart_mem_reserve(mem, account, T20_IN_BYTES, &job.input_ticket);
    if (err == CART_OK) err = cart_mem_reserve(mem, account, wire.out_bytes, &job.output_ticket);
    if (err != CART_OK) return t20_back_out(s, &job, err);

    job.input = (t20_req_t *)env_alloc(&g_env, T20_IN_BYTES);
    if (!job.input) return t20_back_out(s, &job, CART_ERR_NOMEM);
    assert(cart_mem_commit(mem, job.input_ticket, T20_IN_BYTES) == CART_OK);
    *job.input = wire;
    pthread_mutex_lock(&s->mu);
    ++s->doc_refs;
    pthread_mutex_unlock(&s->mu);
    job.holds_doc = true;

    job.output = (t20_out_t *)env_alloc(&g_env, wire.out_bytes);
    if (!job.output) return t20_back_out(s, &job, CART_ERR_NOMEM);
    assert(cart_mem_commit(mem, job.output_ticket, wire.out_bytes) == CART_OK);
    job.output->ticket = job.output_ticket;

    if (job.input->magic != T20_MAGIC) return t20_back_out(s, &job, CART_ERR_INVALID);

    pthread_mutex_lock(&s->mu);
    const bool accepted = s->queue_len < s->queue_cap;
    if (accepted) s->queue[s->queue_len++] = job;
    pthread_mutex_unlock(&s->mu);
    return accepted ? CART_OK : t20_back_out(s, &job, CART_ERR_BUSY);
}

static bool t20_dequeue(t20_svc_t *s, t20_job_t *out)
{
    pthread_mutex_lock(&s->mu);
    const bool got = s->queue_len > 0u;
    if (got) *out = s->queue[--s->queue_len];
    pthread_mutex_unlock(&s->mu);
    return got;
}

static void t20_finish(t20_svc_t *s, t20_job_t *j, cart_err_t status)
{
    assert(j->input->magic == T20_MAGIC && t20_refs(s) > 0u); /* last input read */
    t20_drop_input(s, j);
    const cart_async_resource_t res = {T20_TYPE_OUT, j->output, t20_out_dtor, s};
    s->complete_rc = cart_complete_async(s->host, j->app_gen, j->req_id, status, NULL, 0u, &res);
}

static void t20_cancel(t20_svc_t *s)
{
    t20_job_t job;
    if (t20_dequeue(s, &job)) {
        t20_finish(s, &job, CART_ERR_STALE);
        return;
    }
    pthread_mutex_lock(&s->mu);
    s->cancel_running = s->running;
    pthread_mutex_unlock(&s->mu);
}

static cart_err_t t20_call_sync(void *ctx, cart_host_t *host, cart_mem_account_t account,
                                uint16_t op, const uint8_t *req, size_t req_len,
                                uint8_t *resp, size_t *resp_io_len)
{
    (void)host; (void)account; (void)op; (void)req; (void)req_len; (void)resp; (void)resp_io_len;
    t20_cancel((t20_svc_t *)ctx);
    return CART_OK;
}

static void t20_on_unload(void *ctx, cart_host_t *host, uint32_t old_app_gen)
{
    (void)host; (void)old_app_gen;
    t20_cancel((t20_svc_t *)ctx);
}

static void *t20_worker(void *arg)
{
    t20_svc_t *s = (t20_svc_t *)arg;
    t20_job_t job;
    assert(t20_dequeue(s, &job));
    pthread_mutex_lock(&s->mu);
    s->running = true;
    pthread_cond_broadcast(&s->cv);
    while (!s->release_worker) pthread_cond_wait(&s->cv, &s->mu);
    const cart_err_t status = s->cancel_running ? CART_ERR_STALE : CART_OK;
    s->running = false;
    pthread_mutex_unlock(&s->mu);
    t20_finish(s, &job, status);
    return NULL;
}

enum { T20_CMD_START = 1, T20_CMD_CANCEL, T20_CMD_DROP };

typedef struct {
    uint16_t      svc_id;
    t20_req_t     req;
    cart_handle_t to_drop;
    uint32_t      req_id;
    cart_err_t    start_rc;
    uint32_t      done_count;
    cart_event_t  last_done;
} t20_guest_t;

static t20_svc_t   g_t20_svc;
static t20_guest_t g_t20_guest;

static cart_step_status_t t20_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                   const cart_guest_ops_t *ops, const cart_event_t *ev,
                                   uint32_t insn, uint64_t dl)
{
    (void)r; (void)insn; (void)dl;
    t20_guest_t *g = (t20_guest_t *)ctx;
    if (!ev) return CART_STEP_WAITING;
    if (ev->type == CART_EV_ASYNC_DONE) {
        g->last_done = *ev;
        ++g->done_count;
    } else if (ev->type == CART_EV_UI && ev->arg0 == T20_CMD_START) {
        t20_req_t wire = g->req;
        g->req_id = 0u;
        g->start_rc = ops->svc_start(host, g->svc_id, 1u, (const uint8_t *)&wire, sizeof(wire),
                                     &g->req_id);
        memset(&wire, 0xFF, sizeof(wire));
    } else if (ev->type == CART_EV_UI && ev->arg0 == T20_CMD_CANCEL) {
        assert(ops->svc_call(host, g->svc_id, 2u, NULL, 0u, NULL, NULL) == CART_OK);
    } else if (ev->type == CART_EV_UI && ev->arg0 == T20_CMD_DROP) {
        assert(ops->handle_drop(host, g->to_drop) == CART_OK);
    }
    return CART_STEP_WAITING;
}

static void t20_command(cart_host_t *host, uint32_t cmd)
{
    assert(post_ev(host, CART_EV_UI, 0u, cart_host_app_gen(host), 0u, cmd, 0) == CART_OK);
    pump_until_running(host, 8u);
}

static void t20_expect_app_usage(cart_host_t *host, uint32_t reserved, uint32_t committed)
{
    cart_mem_stats_t ms;
    assert(cart_mem_snapshot(cart_host_memory(host), &ms) == CART_OK);
    assert(ms.active.reserved_bytes == reserved && ms.active.committed_bytes == committed);
    assert(ms.app_pool.reserved_bytes == reserved && ms.app_pool.committed_bytes == committed);
}

/* Accept, complete and consume one ordinary request using the single slot. */
static void t20_expect_next_request_ok(cart_host_t *host, size_t idle_bytes)
{
    t20_svc_t *s = &g_t20_svc;
    t20_guest_t *g = &g_t20_guest;
    const uint32_t done = g->done_count;
    g->req = (t20_req_t){T20_MAGIC, T20_OUT_MAX};

    t20_command(host, T20_CMD_START);
    assert(g->start_rc == CART_OK && g->req_id != 0u);
    const uint32_t accepted_id = g->req_id;
    t20_expect_app_usage(host, 0u, T20_IN_BYTES + T20_OUT_MAX);
    assert(t20_refs(s) == 2u);

    /* The table really has one slot: a second start never reaches the service. */
    const uint32_t calls = s->async_calls;
    t20_command(host, T20_CMD_START);
    assert(g->start_rc == CART_ERR_BUSY && s->async_calls == calls);

    t20_job_t job;
    assert(t20_dequeue(s, &job));
    t20_finish(s, &job, CART_OK);
    assert(s->complete_rc == CART_OK);
    pump_until_running(host, 8u);
    assert(g->done_count == done + 1u);
    assert(g->last_done.arg0 == accepted_id && g->last_done.arg1 == CART_OK);
    assert(g->last_done.handle != CART_HANDLE_INVALID);
    t20_expect_app_usage(host, 0u, T20_OUT_MAX); /* result outlives the job */

    g->to_drop = g->last_done.handle;
    t20_command(host, T20_CMD_DROP);
    t20_expect_app_usage(host, 0u, 0u);
    assert(t20_refs(s) == 1u && g_env.live_bytes == idle_bytes);
}

static cart_host_t *t20_boot(void)
{
    static const cart_service_t svc = {
        .name = "reader", .version = 1u, .ctx = &g_t20_svc,
        .memory = {.max_app_bytes = T20_IN_BYTES + T20_OUT_MAX},
        .call_sync = t20_call_sync, .call_async = t20_call_async, .on_app_unload = t20_on_unload
    };
    env_init(&g_env);
    memset(&g_t20_guest, 0, sizeof(g_t20_guest));
    memset(&g_t20_svc, 0, sizeof(g_t20_svc));
    assert(pthread_mutex_init(&g_t20_svc.mu, NULL) == 0);
    assert(pthread_cond_init(&g_t20_svc.cv, NULL) == 0);
    mock_runner_init(&g_runner, t20_step, &g_t20_guest);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "appA", g_img_a, sizeof(g_img_a), true);
    mock_loader_add_app(&g_loader, "appB", g_img_b, sizeof(g_img_b), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.home_app_id = "fallback";
    g_cfg.async_table_cap = 1u;
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    g_t20_svc.host = host;
    g_t20_svc.queue_cap = 1u;
    assert(cart_register_service(host, &svc, &g_t20_guest.svc_id) == CART_OK);
    assert(cart_host_request_switch(host, "appA", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    t20_open_doc(&g_t20_svc);
    return host;
}

static void t20_teardown(cart_host_t *host)
{
    cart_host_shutdown(host);
    assert(cart_host_destroy(host) == CART_OK);
    assert(pthread_mutex_destroy(&g_t20_svc.mu) == 0);
    assert(pthread_cond_destroy(&g_t20_svc.cv) == 0);
    env_destroy(&g_env);
}

static void test_t20_svc_start_rejections(void)
{
    /* held_* is what must be undone: it proves each case got as far as it claims. */
    static const struct {
        t20_req_t  req;
        uint32_t   fail_nth_alloc; /* 0 = allocator healthy */
        uint32_t   queue_cap;
        cart_err_t expect;
        uint32_t   allocs_tried;
        uint32_t   held_reserved, held_committed, held_refs;
    } cases[] = {
        /* After reservation: output is 1 B over the service cap, no allocation tried. */
        {{T20_MAGIC, T20_OUT_MAX + 1u}, 0u, 1u, CART_ERR_QUOTA, 0u, T20_IN_BYTES, 0u, 1u},
        /* After reservation: same budget fits exactly, the allocator refuses. */
        {{T20_MAGIC, T20_OUT_MAX}, 1u, 1u, CART_ERR_NOMEM, 1u, T20_IN_BYTES + T20_OUT_MAX, 0u, 1u},
        /* After the first of two allocations, input already pinned. */
        {{T20_MAGIC, T20_OUT_MAX}, 2u, 1u, CART_ERR_NOMEM, 2u, T20_OUT_MAX, T20_IN_BYTES, 2u},
        /* After every allocation: decoding the private copy fails. */
        {{0u, T20_OUT_MAX}, 0u, 1u, CART_ERR_INVALID, 2u, 0u, T20_IN_BYTES + T20_OUT_MAX, 2u},
        /* Enqueue failure: the service queue is full. */
        {{T20_MAGIC, T20_OUT_MAX}, 0u, 0u, CART_ERR_BUSY, 2u, 0u, T20_IN_BYTES + T20_OUT_MAX, 2u}
    };
    cart_host_t *host = t20_boot();
    t20_svc_t *s = &g_t20_svc;
    t20_guest_t *g = &g_t20_guest;
    const size_t idle_bytes = g_env.live_bytes;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const uint32_t calls = s->async_calls, done = g->done_count, allocs = g_env.alloc_calls;
        g->req = cases[i].req;
        s->queue_cap = cases[i].queue_cap;
        g_env.fail_on_alloc = cases[i].fail_nth_alloc ? (int)(allocs + cases[i].fail_nth_alloc) : 0;
        t20_command(host, T20_CMD_START);
        g_env.fail_on_alloc = 0;
        s->queue_cap = 1u;

        assert(s->async_calls == calls + 1u);
        assert(g->start_rc == cases[i].expect && g->req_id == 0u);
        assert(g_env.alloc_calls == allocs + cases[i].allocs_tried);
        assert(s->held.active.reserved_bytes == cases[i].held_reserved);
        assert(s->held.active.committed_bytes == cases[i].held_committed);
        assert(s->held_refs == cases[i].held_refs);

        t20_expect_app_usage(host, 0u, 0u);
        assert(t20_refs(s) == 1u && s->doc_freed == 0u && g_env.live_bytes == idle_bytes);
        assert(g->done_count == done); /* rejected: no terminal event */

        t20_expect_next_request_ok(host, idle_bytes);
        assert(g->done_count == done + 1u);
    }
    t20_teardown(host);
}

static void test_t20_cancel_after_acceptance(void)
{
    cart_host_t *host = t20_boot();
    t20_svc_t *s = &g_t20_svc;
    t20_guest_t *g = &g_t20_guest;
    const size_t idle_bytes = g_env.live_bytes;

    /* Queued job, same generation: one STALE terminal event, nothing retained. */
    g->req = (t20_req_t){T20_MAGIC, T20_OUT_MAX};
    t20_command(host, T20_CMD_START);
    assert(g->start_rc == CART_OK && t20_refs(s) == 2u);
    t20_command(host, T20_CMD_CANCEL);
    assert(s->complete_rc == CART_OK && s->out_freed == 1u);
    assert(g->done_count == 1u && g->last_done.arg0 == g->req_id);
    assert(g->last_done.arg1 == CART_ERR_STALE && g->last_done.handle == CART_HANDLE_INVALID);
    t20_expect_app_usage(host, 0u, 0u);
    assert(t20_refs(s) == 1u && s->doc_freed == 0u && g_env.live_bytes == idle_bytes);
    t20_expect_next_request_ok(host, idle_bytes);
    assert(g->done_count == 2u && s->out_freed == 2u);

    /* Running job, same generation, document closed meanwhile: the worker keeps its
     * input and charges until its last read, then completes once with STALE. */
    t20_command(host, T20_CMD_START);
    assert(g->start_rc == CART_OK);
    pthread_t th;
    assert(pthread_create(&th, NULL, t20_worker, s) == 0);
    pthread_mutex_lock(&s->mu);
    while (!s->running) pthread_cond_wait(&s->cv, &s->mu);
    pthread_mutex_unlock(&s->mu);
    g->to_drop = s->doc_handle;
    t20_command(host, T20_CMD_DROP);
    t20_command(host, T20_CMD_CANCEL);
    assert(t20_refs(s) == 1u && s->doc_freed == 0u && g->done_count == 2u);
    t20_expect_app_usage(host, 0u, T20_IN_BYTES + T20_OUT_MAX);
    pthread_mutex_lock(&s->mu);
    s->release_worker = true;
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);
    assert(pthread_join(th, NULL) == 0);
    pump_until_running(host, 8u);
    assert(s->complete_rc == CART_OK && s->doc_freed == 1u && s->out_freed == 3u);
    assert(g->done_count == 3u && g->last_done.arg0 == g->req_id);
    assert(g->last_done.arg1 == CART_ERR_STALE && g->last_done.handle == CART_HANDLE_INVALID);
    t20_expect_app_usage(host, 0u, 0u);
    assert(t20_refs(s) == 0u && g_env.live_bytes == idle_bytes);
    t20_open_doc(s);
    t20_expect_next_request_ok(host, idle_bytes);
    assert(g->done_count == 4u && s->out_freed == 4u);

    /* Queued job cancelled by unload: the generation is gone, so no terminal event. */
    t20_command(host, T20_CMD_START);
    assert(g->start_rc == CART_OK);
    assert(cart_host_request_switch(host, "appB", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(g_runner.loaded_image == g_img_b);
    assert(s->complete_rc == CART_ERR_STALE && s->out_freed == 5u);
    assert(t20_refs(s) == 0u && s->doc_freed == 1u && g->done_count == 4u);
    t20_expect_app_usage(host, 0u, 0u);
    assert(g_env.live_bytes == idle_bytes);
    t20_open_doc(s);
    t20_expect_next_request_ok(host, idle_bytes);
    assert(g->done_count == 5u);

    t20_teardown(host);
}

/* =========================================================================
 * T25: One host, one runner per architecture, chosen by the manifest
 * ========================================================================= */
static cart_step_status_t t25_step(mock_runner_t *r, void *ctx, cart_host_t *host,
                                   const cart_guest_ops_t *ops, const cart_event_t *ev,
                                   uint32_t insn, uint64_t dl)
{
    (void)r; (void)ctx; (void)host; (void)ops; (void)insn; (void)dl;
    if (ev && ev->type == CART_EV_KEY) return ev->arg0 ? CART_STEP_FAULT : CART_STEP_EXITED;
    return CART_STEP_WAITING;
}

static void t25_expect(const mock_runner_t *on, const uint8_t *image, const mock_runner_t *off)
{
    assert(on->is_loaded && on->loaded_image == image && !off->is_loaded);
    assert(on->load_calls == on->unload_calls + 1u && off->load_calls == off->unload_calls);
}

static void t25_key(cart_host_t *host, uint32_t fault)
{
    const cart_event_t ev = {
        .type = CART_EV_KEY, .target_app_gen = cart_host_app_gen(host), .arg0 = fault
    };
    assert(cart_post_event(host, &ev) == CART_OK);
    pump_until_running(host, 16u);
}

static void test_t25_mixed_runners(void)
{
    static mock_runner_t vm;
    env_init(&g_env);
    mock_runner_init(&g_runner, t25_step, NULL);
    mock_runner_init(&vm, t25_step, NULL);
    mock_loader_init(&g_loader, env_now_us, &g_env);
    mock_loader_add_app(&g_loader, "home", g_img_home, sizeof(g_img_home), true);
    mock_loader_add_app(&g_loader, "fallback", g_img_fb, sizeof(g_img_fb), true);
    mock_app_entry_t *cart = mock_loader_add_app(&g_loader, "cart", g_img_a, sizeof(g_img_a), false);

    init_default_cfg(&g_cfg, &g_env, &g_runner, &g_loader);
    g_cfg.runners[CART_ARCH_RV32IM] = mock_runner_interface(&vm);
    cart_host_t *host = cart_host_create(&g_cfg);
    assert(host != NULL);
    assert(cart_host_start(host, "home", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    t25_expect(&g_runner, g_img_home, &vm);

    /* Native -> VM: PAUSE goes to the old runner, START to the new one. */
    assert(cart_host_request_switch(host, "cart", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    t25_expect(&vm, g_img_a, &g_runner);
    assert(g_runner.log[g_runner.log_count - 1u].ev.type == CART_EV_APP_PAUSE);
    assert(vm.log_count == 1u && vm.log[0].ev.type == CART_EV_APP_START);

    t25_key(host, 0u); /* VM app exits to native home */
    t25_expect(&g_runner, g_img_home, &vm);

    assert(cart_host_request_switch(host, "cart", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    t25_key(host, 1u); /* VM app faults to native fallback */
    t25_expect(&g_runner, g_img_fb, &vm);

    vm.fail_next_load = CART_ERR_NOMEM; /* failed VM load leaves native recovery intact */
    assert(cart_host_request_switch(host, "cart", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(vm.load_calls == vm.unload_calls + 1u && !vm.is_loaded);
    assert(g_runner.is_loaded && g_runner.loaded_image == g_img_fb);

    /* Copied bytes that call themselves native reach neither runner. */
    const uint32_t vm_loads = vm.load_calls, native_loads = g_runner.load_calls;
    cart->manifest.arch = CART_ARCH_NATIVE;
    cart->manifest.image_bytes = 0u;
    assert(cart_host_request_switch(host, "cart", NULL, 0u) == CART_OK);
    pump_until_running(host, 16u);
    assert(vm.load_calls == vm_loads && g_runner.load_calls == native_loads);
    assert(g_runner.is_loaded && g_runner.loaded_image == g_img_fb);

    cart_host_shutdown(host);
    assert(!g_runner.is_loaded && mock_loader_live_count(&g_loader) == 0u);
    assert(cart_host_destroy(host) == CART_OK);

    /* A host without the VM still refuses the cartridge, and says what it runs. */
    cart->manifest.arch = CART_ARCH_RV32IM;
    cart->manifest.image_bytes = (uint32_t)cart->image_len;
    cfg_only_runner(&g_cfg, &g_runner, CART_ARCH_NATIVE);
    host = cart_host_create(&g_cfg);
    assert(host != NULL);
    cart_preflight_diag_t first;
    assert(cart_host_check_manifest(host, "cart", &cart->manifest, false, &first, NULL, NULL,
                                    NULL) == CART_ERR_INVALID);
    assert(first.reason == CART_PF_ARCH_MISMATCH);
    assert(first.expected == CART_ARCH_RV32IM && first.actual == CART_ARCH_NATIVE);
    assert(cart_host_destroy(host) == CART_OK);
    env_destroy(&g_env);
}

typedef void (*test_fn_t)(void);
static test_fn_t volatile g_test_suite[] = {
    test_t00_create_oom_and_zero_runtime_alloc,
    test_t01_handle_gen_type_scope,
    test_t01_guest_drop_app_scope_only,
    test_t02_stale_async_and_worker_input,
    test_t03_start_before_system_event,
    test_t03_t06_post_accepts_ordinary_only,
    test_t04_deadline_slow_load_and_r2_2,
    test_t05_multi_service_coalesce,
    test_t06_async_full_fifo_and_fairness,
    test_t06_r5_deferred_dispatch,
    test_t07_launch_args_and_blob,
    test_t08_preflight_and_launch_fail_slot,
    test_t08_r5_deferred_launch_failed,
    test_t09_two_stage_loader,
    test_t10_version_policy_and_visitor,
    test_t11_launcher_and_pending_drop,
    test_t12_single_app_mode,
    test_t13_pause_budget_and_wall,
    test_t14_multithread_shutdown,
    test_t14_destroy_with_live_ticket,
    test_t18_21_host_memory_integration,
    test_t20_svc_start_rejections,
    test_t20_cancel_after_acceptance,
    test_t25_mixed_runners
};

int main(void)
{
    for (size_t i = 0; i < sizeof(g_test_suite) / sizeof(g_test_suite[0]); ++i) {
        g_test_suite[i]();
    }
    return 0;
}
