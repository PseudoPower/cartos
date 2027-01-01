#ifndef CARTOS_HEADLESS_ENV_H
#define CARTOS_HEADLESS_ENV_H

/* Real Core + Native Runner + static loader, with a counted heap, a manual
 * clock and a real mutex. Every headless test boots through this. */
#include "cart_host.h"
#include "cart_registry.h"
#include "native_runner.h"
#include "static_loader.h"

#include <pthread.h>
#include <string.h>

#undef NDEBUG
#include <assert.h>

#define KIB 1024u
#define MIB (1024u * 1024u)

typedef struct {
    pthread_mutex_t      host_mu;
    pthread_mutex_t      env_mu;
    uint64_t             now_us;
    size_t               live_bytes;
    uint32_t             live_allocs;
    uint32_t             fail_allocs; /* fail this many upcoming allocations */
    cart_native_runner_t runner;
    cart_static_loader_t loader;
    cart_host_cfg_t      cfg;
    cart_host_t         *host;
} hl_env_t;

/* Fills env->cfg with launcher-mode defaults; adjust it, then hl_create(). */
void hl_init(hl_env_t *env, const cart_registry_t *reg, const char *home, const char *fallback);
void hl_create(hl_env_t *env);
void hl_register(hl_env_t *env, const cart_service_t *svc, uint16_t *out_id);

/* Pump until nothing is runnable. Returns the last result. */
cart_pump_result_t hl_settle(hl_env_t *env);
void hl_start(hl_env_t *env, const char *app_id);
void hl_post(hl_env_t *env, uint16_t type, uint32_t arg0, int32_t arg1);

/* Shutdown, destroy, and prove that nothing leaked. */
void hl_finish(hl_env_t *env);

/* For doubles that own memory: the same counted heap. */
void *hl_alloc(void *ctx, size_t size);
void  hl_free(void *ctx, void *ptr);

/* Service "probe" v1. op = tag, payload = up to HL_REPORT_MAX bytes the app reports. */
#define HL_REPORT_MAX 160u
typedef struct {
    uint16_t op;
    uint8_t  len;
    uint8_t  data[HL_REPORT_MAX];
} hl_report_t;

#define HL_PROBE_CAP 128u
typedef struct {
    hl_report_t    log[HL_PROBE_CAP];
    uint32_t       count;
    cart_service_t svc;
} hl_probe_t;

void hl_probe_init(hl_probe_t *p);
/* nth report (from 0) with this op, NULL if there are fewer. */
const hl_report_t *hl_probe_find(const hl_probe_t *p, uint16_t op, uint32_t nth);
uint32_t hl_probe_count(const hl_probe_t *p, uint16_t op);

#endif
