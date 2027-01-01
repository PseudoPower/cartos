#include "hl_env.h"

#include <stdalign.h>
#include <stdio.h>
#include <stdlib.h>

typedef union {
    size_t      size;
    max_align_t align;
} hdr_t;

void *hl_alloc(void *ctx, size_t size)
{
    hl_env_t *e = (hl_env_t *)ctx;
    assert(pthread_mutex_lock(&e->env_mu) == 0);
    const bool pass = e->pass_allocs > 0u;
    const bool fail = !pass && e->fail_allocs > 0u;
    if (pass) --e->pass_allocs;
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

#if HL_CART
/* ---- Files in HL_CART_DIR. ---- */
static cart_err_t file_open(void *ctx, const char *uri, size_t len, void **out_file, uint64_t *out_size)
{
    static char path[1024];
    const int n = snprintf(path, sizeof(path), "%s/%.*s", HL_CART_DIR, (int)len, uri);
    assert(n > 0 && (size_t)n < sizeof(path));
    FILE *f = fopen(path, "rb");
    if (!f) return CART_ERR_NOT_FOUND;
    assert(fseek(f, 0, SEEK_END) == 0);
    *out_size = (uint64_t)ftell(f);
    *out_file = f;
    ++((hl_env_t *)ctx)->open_files;
    return CART_OK;
}

static cart_err_t file_read(void *ctx, void *file, uint64_t offset, void *dst, size_t n)
{
    (void)ctx;
    if (fseek((FILE *)file, (long)offset, SEEK_SET) != 0) return CART_ERR_IO;
    return fread(dst, 1u, n, (FILE *)file) == n ? CART_OK : CART_ERR_IO;
}

static void file_close(void *ctx, void *file)
{
    --((hl_env_t *)ctx)->open_files;
    assert(fclose((FILE *)file) == 0);
}

static cart_err_t find_cart(void *ctx, const char *app_id, cart_location_t *out)
{
    hl_env_t *env = (hl_env_t *)ctx; /* IDs in these tests are plain file names */
    (void)snprintf(env->uri, sizeof(env->uri), "%s.cart", app_id);
    out->uri = env->uri;
    return CART_OK;
}

static void use_carts(hl_env_t *env)
{
    static cart_loader_cfg_t carts;
    cart_rv32vm_runner_init(&env->vm, &env->cfg.sys);
    env->cfg.runners[CART_ARCH_RV32IM] = cart_rv32vm_runner_interface(&env->vm);
    carts.sys = env->cfg.sys; /* one by one: a literal would take a stack copy */
    carts.files.ctx = env;
    carts.files.open = file_open;
    carts.files.read_at = file_read;
    carts.files.close = file_close;
    carts.isa_flags = cart_rv32vm_isa_flags();
    carts.find = find_cart;
    carts.find_ctx = env;
    cart_loader_init(&env->carts, &carts);
    env->cfg.loader = cart_loader_interface(&env->carts);
}
#endif

/* ---- Trace: a layer between Core and a runner, the same for both kinds. ---- */
bool hl_trace_enabled = true;
static FILE *trace;
static const cart_guest_ops_t *traced_ops;

static void put(const char *what, const void *data, size_t len)
{
    if (!trace || !hl_trace_enabled) return;
    (void)fputs(what, trace);
    for (size_t i = 0u; data && i < len; ++i) (void)fprintf(trace, "%02x", ((const uint8_t *)data)[i]);
}

static void put_num(const char *what, int64_t v)
{
    if (trace && hl_trace_enabled) (void)fprintf(trace, "%s%lld", what, (long long)v);
}

static cart_err_t t_bind(cart_host_t *host, const char *name, uint16_t ver, uint16_t *out_id)
{
    const cart_err_t err = traced_ops->svc_bind(host, name, ver, out_id);
    put("bind ", name, strlen(name));
    put_num(" v", ver);
    put_num(" = ", err);
    put_num(" id ", *out_id);
    put("\n", NULL, 0u);
    return err;
}

static cart_err_t t_call(cart_host_t *host, uint16_t svc, uint16_t op, const uint8_t *req, size_t req_len,
                         uint8_t *resp, size_t *resp_io_len)
{
    put_num("call ", svc);
    put_num(" op ", op);
    put(" req ", req, req_len);
    put_num(" room ", resp_io_len ? (int64_t)*resp_io_len : -1);
    const cart_err_t err = traced_ops->svc_call(host, svc, op, req, req_len, resp, resp_io_len);
    put_num(" = ", err);
    if (resp_io_len) put_num(" len ", (int64_t)*resp_io_len);
    put(" resp ", resp, err == CART_OK && resp_io_len ? *resp_io_len : 0u);
    put("\n", NULL, 0u);
    return err;
}

static cart_err_t t_start(cart_host_t *host, uint16_t svc, uint16_t op, const uint8_t *req, size_t req_len,
                          uint32_t *out_req_id)
{
    put_num("start ", svc);
    put_num(" op ", op);
    put(" req ", req, req_len);
    const cart_err_t err = traced_ops->svc_start(host, svc, op, req, req_len, out_req_id);
    put_num(" = ", err);
    put_num(" id ", *out_req_id);
    put("\n", NULL, 0u);
    return err;
}

static cart_err_t t_drop(cart_host_t *host, cart_handle_t h)
{
    const cart_err_t err = traced_ops->handle_drop(host, h);
    put_num("drop ", h);
    put_num(" = ", err);
    put("\n", NULL, 0u);
    return err;
}

static cart_err_t t_blob(cart_host_t *host, cart_handle_t blob, uint32_t offset, uint8_t *dst,
                         size_t *io_len, uint32_t *out_total)
{
    const cart_err_t err = traced_ops->blob_read(host, blob, offset, dst, io_len, out_total);
    put_num("blob ", blob);
    put_num(" at ", offset);
    put_num(" = ", err);
    put(" data ", dst, err == CART_OK ? *io_len : 0u);
    if (out_total) put_num(" of ", *out_total);
    put("\n", NULL, 0u);
    return err;
}

static cart_err_t t_launch(cart_host_t *host, const char *app_id, const uint8_t *args, size_t args_len)
{
    const cart_err_t err = traced_ops->launch_app(host, app_id, args, args_len);
    put("launch ", app_id, strlen(app_id));
    put(" args ", args, args_len);
    put_num(" = ", err);
    put("\n", NULL, 0u);
    return err;
}

static void t_log(cart_host_t *host, int level, const char *msg, size_t len)
{
    put_num("log ", level);
    put(" ", msg, len);
    put("\n", NULL, 0u);
    traced_ops->log_msg(host, level, msg, len);
}

static cart_err_t traced_load(void *ctx, const uint8_t *image, size_t len)
{
    const hl_traced_t *t = (const hl_traced_t *)ctx;
    return t->runner.load(t->runner.ctx, image, len);
}

static cart_step_status_t traced_step(void *ctx, cart_host_t *host, const cart_guest_ops_t *ops,
                                      const cart_event_t *ev, uint32_t budget, uint64_t deadline_us)
{
    static const cart_guest_ops_t traced = {
        .svc_bind = t_bind, .svc_call = t_call, .svc_start = t_start, .handle_drop = t_drop,
        .blob_read = t_blob, .launch_app = t_launch, .log_msg = t_log
    };
    const hl_traced_t *t = (const hl_traced_t *)ctx;
    traced_ops = ops;
    if (ev) put("event ", ev, sizeof(*ev));
    if (ev) put("\n", NULL, 0u);
    const cart_step_status_t st =
        t->runner.step(t->runner.ctx, host, &traced, ev, budget, deadline_us);
    if (st != CART_STEP_BUDGET_HIT) { /* how often that happens is up to the runner */
        put_num("done ", st);
        put("\n", NULL, 0u);
    }
    return st;
}

static void traced_unload(void *ctx)
{
    const hl_traced_t *t = (const hl_traced_t *)ctx;
    put("unload\n", NULL, 0u);
    t->runner.unload(t->runner.ctx);
}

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
    cart_native_runner_init(&env->runner, &sys, reg);
    cart_static_loader_init(&env->loader, reg);
    env->cfg = (cart_host_cfg_t){
        .sys = sys,
        .runners[CART_ARCH_NATIVE] = cart_native_runner_interface(&env->runner),
        .loader = cart_static_loader_interface(&env->loader),
        .mode = CART_HOST_MODE_LAUNCHER,
        .home_app_id = home,
        .fallback_app_id = fallback,
        .supported_abi_ver = CART_GUEST_ABI_VERSION,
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
#if HL_CART
    use_carts(env);
#endif
}

void hl_create(hl_env_t *env)
{
    const char *path = getenv("HL_TRACE");
    if (path && !trace) {
        trace = fopen(path, "w");
        assert(trace);
    }
    cart_host_cfg_t cfg = env->cfg;
    for (uint32_t i = 0u; i < CART_ARCH_SLOTS; ++i) {
        if (!cfg.runners[i].step) continue;
        env->traced[i].runner = cfg.runners[i];
        cfg.runners[i] = (cart_runner_t){
            .ctx = &env->traced[i], .load = traced_load, .step = traced_step, .unload = traced_unload
        };
    }
    env->host = cart_host_create(&cfg);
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

const char *hl_foreground(hl_env_t *env)
{
    const char *id = "";
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < CART_STATIC_LOADER_SLOTS; ++i) {
        if (!env->loader.slots[i].load_id) continue;
        id = env->loader.slots[i].app->id;
        ++n;
    }
#if HL_CART
    static cart_manifest_t m;
    for (uint32_t i = 0u; i < CART_LOADER_SLOTS; ++i) {
        const cart_loader_slot_t *s = &env->carts.slots[i];
        if (!s->load_id) continue;
        const uint8_t *image = s->mapped ? s->mapped : s->copy;
        const cart_image_part_t *p = &s->info.manifest;
        assert(image && cart_image_manifest(image + p->offset, p->length, &s->info, true, &m, NULL) == CART_OK);
        id = m.id;
        ++n;
    }
#endif
    return n == 1u ? id : "";
}

void hl_finish(hl_env_t *env)
{
    cart_host_shutdown(env->host);
    assert(cart_static_loader_live(&env->loader) == 0u);
    assert(!env->runner.entry && !env->runner.state);
#if HL_CART
    assert(cart_loader_live(&env->carts) == 0u && env->open_files == 0u && !env->vm.vm.rw);
#endif
    assert(cart_host_destroy(env->host) == CART_OK);
    assert(env->live_allocs == 0u && env->live_bytes == 0u);
    assert(pthread_mutex_destroy(&env->host_mu) == 0);
    assert(pthread_mutex_destroy(&env->env_mu) == 0);
    if (trace) (void)fflush(trace);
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
