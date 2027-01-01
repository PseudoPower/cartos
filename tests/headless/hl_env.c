#include "hl_env.h"

#include <stdalign.h>
#include <stdlib.h>

typedef union {
    size_t      size;
    max_align_t align;
} hdr_t;

void *hl_alloc(void *ctx, size_t size)
{
    hl_env_t *e = (hl_env_t *)ctx;
    assert(pthread_mutex_lock(&e->env_mu) == 0);
    const bool fail = e->fail_allocs > 0u;
    if (fail) --e->fail_allocs;
    assert(pthread_mutex_unlock(&e->env_mu) == 0);
    if (fail) return NULL;

    hdr_t *h = (hdr_t *)malloc(sizeof(*h) + size);
    assert(h);
    h->size = size;
    memset(h + 1, 0xA5, size); /* callers must not rely on zeroed memory */
    assert(pthread_mutex_lock(&e->env_mu) == 0);
    e->live_bytes += size;
    ++e->live_allocs;
    assert(pthread_mutex_unlock(&e->env_mu) == 0);
    return h + 1;
}

void hl_free(void *ctx, void *ptr)
{
    if (!ptr) return;
    hl_env_t *e = (hl_env_t *)ctx;
    hdr_t *h = (hdr_t *)ptr - 1;
    assert(pthread_mutex_lock(&e->env_mu) == 0);
    assert(e->live_allocs > 0u && e->live_bytes >= h->size);
    e->live_bytes -= h->size;
    --e->live_allocs;
    assert(pthread_mutex_unlock(&e->env_mu) == 0);
    free(h);
}

static uint64_t now_us(void *ctx) { return ((hl_env_t *)ctx)->now_us; }
static void lock(void *ctx) { assert(pthread_mutex_lock(&((hl_env_t *)ctx)->host_mu) == 0); }
static void unlock(void *ctx) { assert(pthread_mutex_unlock(&((hl_env_t *)ctx)->host_mu) == 0); }

void hl_init(hl_env_t *env, const cart_registry_t *reg, const char *home, const char *fallback)
{
    memset(env, 0, sizeof(*env));
    assert(pthread_mutex_init(&env->host_mu, NULL) == 0);
    assert(pthread_mutex_init(&env->env_mu, NULL) == 0);
    assert(cart_registry_validate(reg, home, fallback, NULL) == CART_OK);

    const cart_sys_hal_t sys = {
        .ctx = env, .alloc_fn = hl_alloc, .free_fn = hl_free, .now_us = now_us,
        .lock_fn = lock, .unlock_fn = unlock
    };
    cart_native_runner_init(&env->runner, &sys);
    cart_static_loader_init(&env->loader, reg);
    env->cfg = (cart_host_cfg_t){
        .sys = sys,
        .runner = cart_native_runner_interface(&env->runner),
        .loader = cart_static_loader_interface(&env->loader),
        .mode = CART_HOST_MODE_LAUNCHER,
        .home_app_id = home,
        .fallback_app_id = fallback,
        .supported_abi_ver = CART_GUEST_ABI_VERSION,
        .runner_arch = CART_ARCH_NATIVE,
        .max_app_ram_bytes = 256u * KIB,
        .memory = {
            .max_app_host_bytes = 1u * MIB, .app_pool_bytes = 2u * MIB,
            .system_pool_bytes = 256u * KIB, .background_pool_bytes = 0u
        },
        .event_wall_timeout_ms = 300u,
        .event_exec_timeout_ms = 100u,
        .pause_budget_insns = 20000u,
        .pause_wall_timeout_ms = 30u
    };
}

void hl_create(hl_env_t *env)
{
    env->host = cart_host_create(&env->cfg);
    assert(env->host);
}

void hl_register(hl_env_t *env, const cart_service_t *svc, uint16_t *out_id)
{
    assert(cart_register_service(env->host, svc, out_id) == CART_OK);
}

cart_pump_result_t hl_settle(hl_env_t *env)
{
    cart_pump_result_t r = {0};
    for (uint32_t i = 0u; i < 200u; ++i) {
        r = cart_host_pump(env->host, 50000u, 4000u);
        env->now_us += 1000u;
        if (!r.needs_more && !r.waiting_load) return r;
    }
    assert(false && "host did not settle");
    return r;
}

void hl_start(hl_env_t *env, const char *app_id)
{
    assert(cart_host_start(env->host, app_id, NULL, 0u) == CART_OK);
    (void)hl_settle(env);
}

void hl_post(hl_env_t *env, uint16_t type, uint32_t arg0, int32_t arg1)
{
    const cart_event_t ev = {
        .type = type, .target_app_gen = cart_host_app_gen(env->host), .arg0 = arg0, .arg1 = arg1
    };
    assert(cart_post_event(env->host, &ev) == CART_OK);
}

void hl_finish(hl_env_t *env)
{
    cart_host_shutdown(env->host);
    assert(cart_static_loader_live(&env->loader) == 0u);
    assert(!env->runner.entry && !env->runner.state);
    assert(cart_host_destroy(env->host) == CART_OK);
    assert(env->live_allocs == 0u && env->live_bytes == 0u);
    assert(pthread_mutex_destroy(&env->host_mu) == 0);
    assert(pthread_mutex_destroy(&env->env_mu) == 0);
}

static cart_err_t probe_call(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                             const uint8_t *req, size_t req_len, uint8_t *resp, size_t *resp_io_len)
{
    (void)host; (void)account; (void)resp; (void)resp_io_len;
    hl_probe_t *p = (hl_probe_t *)ctx;
    assert(p->count < HL_PROBE_CAP && req_len <= sizeof(p->log[0].data));
    hl_report_t *e = &p->log[p->count++];
    *e = (hl_report_t){.op = op, .len = (uint8_t)req_len};
    if (req_len) memcpy(e->data, req, req_len);
    return CART_OK;
}

void hl_probe_init(hl_probe_t *p)
{
    memset(p, 0, sizeof(*p));
    p->svc = (cart_service_t){
        .name = "probe", .version = 1u, .ctx = p, .call_sync = probe_call
    };
}

const hl_report_t *hl_probe_find(const hl_probe_t *p, uint16_t op, uint32_t nth)
{
    for (uint32_t i = 0u; i < p->count; ++i) {
        if (p->log[i].op == op && nth-- == 0u) return &p->log[i];
    }
    return NULL;
}

uint32_t hl_probe_count(const hl_probe_t *p, uint16_t op)
{
    uint32_t n = 0u;
    while (hl_probe_find(p, op, n)) ++n;
    return n;
}
