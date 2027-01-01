/* Host-side tests of the real ledger with a POSIX implementation of the HAL lock. */
#include "cart_mem_internal.h"
#include <pthread.h>
#include <string.h>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

#define MIB (1024u * 1024u)
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static void lock(void *ctx) { assert(!pthread_mutex_lock(ctx)); }
static void unlock(void *ctx) { assert(!pthread_mutex_unlock(ctx)); }

static const cart_service_t reader = {
    .name = "reader", .version = 1, .memory = {.max_app_bytes = UINT32_MAX}
};
static const cart_service_t ui = {
    .name = "ui.tree", .version = 1, .memory = {.max_app_bytes = 64, .allow_system = true}
};
static const cart_service_t audio = {
    .name = "audio", .version = 1, .memory = {.allow_background = true}
};
static const cart_service_t *const registry[CART_SERVICE_CAP] = {&reader, &ui, &audio};
static const cart_mem_account_t page = {1, 1, CART_MEM_APP};
static const cart_mem_account_t tree = {1, 2, CART_MEM_APP};
static const cart_mem_account_t font = {0, 2, CART_MEM_SYSTEM};
static const cart_mem_account_t music = {0, 3, CART_MEM_BACKGROUND};
static cart_mem_ledger_t ledger;
static cart_host_cfg_t cfg;

static void reset(uint32_t capacity)
{
    memset(&ledger, 0, sizeof(ledger));
    cfg.sys = (cart_sys_hal_t){.ctx = &mutex, .lock_fn = lock, .unlock_fn = unlock};
    cfg.memory = (cart_mem_profile_t){capacity, capacity, 128, 32};
    ledger.cfg = &cfg;
    ledger.services = registry;
}

static cart_err_t activate(uint32_t gen, uint32_t min, uint32_t pref)
{
    const cart_resource_req_t req = {min, pref};
    lock(&mutex);
    const cart_err_t status = cart_mem_activate_locked(&ledger, gen, &req);
    unlock(&mutex);
    return status;
}

static void retire(bool shutdown)
{
    lock(&mutex);
    cart_mem_retire_locked(&ledger, shutdown);
    unlock(&mutex);
}

static const cart_mem_stats_t *stats(void)
{
    static cart_mem_stats_t snapshot; /* by pointer: GCC gives every by-value call its own frame slot */
    assert(cart_mem_snapshot(&ledger, &snapshot) == CART_OK);
    return &snapshot;
}

static void test_profile(void)
{
    static cart_manifest_t m = {.id = "weread", .resources = {3 * MIB / 2, 3 * MIB}};
    cart_mem_profile_t p = {.max_app_host_bytes = MIB, .app_pool_bytes = 6 * MIB};
    uint32_t grant;
    cart_preflight_diag_t diag;
    assert(cart_mem_plan(&p, &m, &diag, &grant) == CART_ERR_QUOTA);
    assert(diag.reason == CART_PF_HOST_MEMORY_EXCEEDED && !strcmp(diag.app_id, "weread"));
    assert(!grant && diag.expected == 3 * MIB / 2 && diag.actual == MIB);
    p.max_app_host_bytes = 3 * MIB / 2;
    assert(cart_mem_plan(&p, &m, &diag, &grant) == CART_OK && grant == 3 * MIB / 2);
    assert(diag.reason == CART_PF_OK);
    p.max_app_host_bytes = 6 * MIB;
    assert(cart_mem_plan(&p, &m, &diag, &grant) == CART_OK && grant == 3 * MIB);
    p.app_pool_bytes = 2 * MIB;
    assert(cart_mem_plan(&p, &m, &diag, &grant) == CART_OK && grant == 2 * MIB);
    m.resources.host_memory_preferred_bytes = 1;
    assert(cart_mem_plan(&p, &m, &diag, &grant) == CART_ERR_INVALID);
    assert(diag.reason == CART_PF_MANIFEST_INVALID && !grant);
    m.resources.host_memory_preferred_bytes = 0;
    assert(cart_mem_plan(&p, &m, &diag, &grant) == CART_OK && grant == 2 * MIB);
    m.resources = (cart_resource_req_t){0};
    assert(cart_mem_plan(&p, &m, &diag, &grant) == CART_OK && grant == 2 * MIB);
    p.max_app_host_bytes = 0;
    assert(cart_mem_plan(&p, &m, &diag, &grant) == CART_OK && grant == 0);
    memset(m.id, 'x', sizeof(m.id));
    assert(cart_mem_plan(&p, &m, &diag, &grant) == CART_ERR_INVALID);
    assert(diag.reason == CART_PF_MANIFEST_INVALID && !grant);
}

static void test_accounting(void)
{
    reset(200);
    assert(activate(1, 0, 100) == CART_OK);
    cart_mem_ticket_t a, b, ignored = 0;
    assert(cart_mem_reserve(&ledger, tree, 64, &a) == CART_OK);
    assert(cart_mem_reserve(&ledger, tree, 1, &ignored) == CART_ERR_QUOTA); /* service */
    assert(cart_mem_reserve(&ledger, page, 37, &ignored) == CART_ERR_QUOTA); /* app */
    assert(!ignored && stats()->active.reserved_bytes == 64);
    assert(cart_mem_commit(&ledger, a, 65) == CART_ERR_OVERFLOW);
    assert(cart_mem_commit(&ledger, a, 0) == CART_ERR_INVALID);
    assert(cart_mem_commit(&ledger, a, 40) == CART_OK);
    assert(cart_mem_commit(&ledger, a, 40) == CART_ERR_STALE);
    assert(cart_mem_reserve(&ledger, page, 60, &b) == CART_OK);
    assert(stats()->active.peak_bytes == 100 && stats()->active.committed_bytes == 40);
    assert(cart_mem_release(&ledger, a) == CART_OK);
    assert(cart_mem_release(&ledger, b) == CART_OK); /* failed allocation or enqueue */
    assert(!stats()->active.committed_bytes && !stats()->active.reserved_bytes);
    assert(cart_mem_reserve(&ledger, tree, 64, &b) == CART_OK);
    assert(cart_mem_release(&ledger, a) == CART_ERR_STALE); /* slot reused */
    assert(stats()->active.reserved_bytes == 64);
    assert(cart_mem_release(&ledger, b) == CART_OK);
}

static void test_draining(void)
{
    reset(100);
    assert(activate(1, 0, 0) == CART_OK);
    cart_mem_ticket_t a, b, c, ignored;
    assert(cart_mem_reserve(&ledger, page, 60, &a) == CART_OK);
    assert(cart_mem_reserve(&ledger, page, 10, &b) == CART_OK);
    assert(cart_mem_commit(&ledger, b, 10) == CART_OK);
    retire(false);
    assert(activate(2, 31, 100) == CART_ERR_BUSY);
    assert(stats()->app_gen == 0 && stats()->app_pool.reserved_bytes == 60);
    assert(activate(2, 30, 100) == CART_OK);
    assert(stats()->grant_bytes == 30);
    const cart_mem_account_t next = {2, 1, CART_MEM_APP};
    assert(cart_mem_reserve(&ledger, next, 30, &c) == CART_OK);
    assert(cart_mem_reserve(&ledger, page, 1, &ignored) == CART_ERR_STALE);
    assert(cart_mem_commit(&ledger, a, 50) == CART_OK); /* finish an old allocation */
    assert(cart_mem_release(&ledger, a) == CART_OK);
    assert(cart_mem_release(&ledger, b) == CART_OK);
    assert(stats()->active.reserved_bytes == 30 && stats()->app_pool.peak_bytes == 100);
    assert(cart_mem_reserve(&ledger, next, 1, &ignored) == CART_ERR_QUOTA);
    assert(cart_mem_release(&ledger, c) == CART_OK);
    assert(!stats()->app_pool.committed_bytes && !stats()->app_pool.reserved_bytes);
    retire(false);
    assert(activate(1, 0, 0) == CART_ERR_STALE);
    assert(activate(3, 0, 0) == CART_OK && stats()->grant_bytes == 100);
}

static void test_independent_pools(void)
{
    reset(100);
    assert(activate(1, 0, 0) == CART_OK);
    cart_mem_ticket_t a, b, ignored;
    cart_mem_account_t invalid = {0, 1, CART_MEM_SYSTEM};
    assert(cart_mem_reserve(&ledger, invalid, 1, &ignored) == CART_ERR_DENIED);
    invalid = (cart_mem_account_t){1, 3, CART_MEM_BACKGROUND};
    assert(cart_mem_reserve(&ledger, invalid, 1, &ignored) == CART_ERR_DENIED);
    const cart_mem_account_t zero_cap = {1, 3, CART_MEM_APP};
    assert(cart_mem_reserve(&ledger, zero_cap, 1, &ignored) == CART_ERR_QUOTA);
    assert(cart_mem_reserve(&ledger, font, 128, &a) == CART_OK);
    assert(cart_mem_commit(&ledger, a, 128) == CART_OK);
    assert(cart_mem_reserve(&ledger, font, 1, &ignored) == CART_ERR_QUOTA);
    assert(cart_mem_reserve(&ledger, music, 32, &b) == CART_OK);
    assert(cart_mem_reserve(&ledger, music, 1, &ignored) == CART_ERR_QUOTA);
    assert(!stats()->active.peak_bytes);
    retire(false);
    assert(activate(2, 0, 0) == CART_OK);
    assert(stats()->background.reserved_bytes == 32 && stats()->system.committed_bytes == 128);
    retire(true);
    assert(cart_mem_reserve(&ledger, font, 1, &ignored) == CART_ERR_STALE);
    assert(cart_mem_release(&ledger, a) == CART_OK);
    assert(cart_mem_release(&ledger, b) == CART_OK);
    assert(!stats()->system.committed_bytes && !stats()->background.reserved_bytes);
}

static void test_capacity_and_overflow(void)
{
    static cart_mem_ticket_t tickets[CART_MEM_TICKETS];
    reset(UINT32_MAX);
    assert(activate(1, 0, 0) == CART_OK);
    cart_mem_ticket_t ignored;
    assert(cart_mem_snapshot(&ledger, NULL) == CART_ERR_INVALID);
    const cart_mem_account_t no_service = {1, CART_SERVICE_CAP + 1, CART_MEM_APP};
    assert(cart_mem_reserve(&ledger, no_service, 1, &ignored) == CART_ERR_INVALID);
    assert(cart_mem_reserve(&ledger, page, 0, &ignored) == CART_ERR_INVALID);
#if SIZE_MAX > UINT32_MAX
    assert(cart_mem_reserve(&ledger, page, SIZE_MAX, &ignored) == CART_ERR_OVERFLOW);
#endif
    assert(cart_mem_reserve(&ledger, page, UINT32_MAX, &tickets[0]) == CART_OK);
    assert(cart_mem_reserve(&ledger, page, 1, &ignored) == CART_ERR_QUOTA);
    assert(cart_mem_release(&ledger, tickets[0]) == CART_OK);
    for (unsigned i = 0; i < CART_MEM_TICKETS; ++i)
        assert(cart_mem_reserve(&ledger, page, 1, &tickets[i]) == CART_OK);
    assert(cart_mem_reserve(&ledger, page, 1, &ignored) == CART_ERR_BUSY);
    assert(stats()->active.reserved_bytes == CART_MEM_TICKETS);
    for (unsigned i = 0; i < CART_MEM_TICKETS; ++i)
        assert(cart_mem_release(&ledger, tickets[i]) == CART_OK);
    ledger.last_ticket = UINT64_MAX;
    assert(cart_mem_reserve(&ledger, page, 1, &ignored) == CART_ERR_OVERFLOW);
    assert(!stats()->active.reserved_bytes);
}

/* One physical allocation, two references, one ticket. */
static unsigned refs;
static cart_mem_ticket_t shared;
static void retain(const cart_surface_desc_t *s) { (void)s; ++refs; }
static void drop(const cart_surface_desc_t *s)
{
    (void)s;
    assert(refs > 0);
    if (!--refs) assert(cart_mem_release(&ledger, shared) == CART_OK);
}

static void test_shared_surface(void)
{
    reset(100);
    assert(activate(1, 0, 0) == CART_OK);
    const cart_surface_desc_t surface = {.retain = retain, .release = drop};
    assert(cart_mem_reserve(&ledger, page, 80, &shared) == CART_OK);
    assert(cart_mem_commit(&ledger, shared, 80) == CART_OK);
    refs = 1;
    surface.retain(&surface); /* Canvas */
    assert(stats()->active.committed_bytes == 80);
    surface.release(&surface); /* handle_drop */
    retire(false);
    assert(stats()->app_pool.committed_bytes == 80);
    surface.release(&surface); /* last display read */
    assert(stats()->app_pool.committed_bytes == 0);
}

typedef struct {
    cart_mem_ticket_t ticket;
    cart_err_t result;
} request_t;

static pthread_cond_t start = PTHREAD_COND_INITIALIZER;
static bool go;

static void *contend(void *arg)
{
    request_t *r = arg;
    lock(&mutex);
    while (!go) assert(!pthread_cond_wait(&start, &mutex));
    unlock(&mutex);
    r->result = cart_mem_reserve(&ledger, page, 40, &r->ticket);
    return NULL;
}

static void test_concurrent_reservation(void)
{
    reset(100);
    assert(activate(1, 0, 0) == CART_OK);
    pthread_t threads[8];
    request_t requests[8] = {0};
    for (unsigned i = 0; i < 8; ++i)
        assert(!pthread_create(&threads[i], NULL, contend, &requests[i]));
    lock(&mutex);
    go = true;
    assert(!pthread_cond_broadcast(&start));
    unlock(&mutex);
    for (unsigned i = 0; i < 8; ++i) assert(!pthread_join(threads[i], NULL));
    assert(stats()->active.peak_bytes == 80);
    unsigned accepted = 0;
    for (unsigned i = 0; i < 8; ++i) {
        if (requests[i].result == CART_OK) {
            ++accepted;
            assert(cart_mem_release(&ledger, requests[i].ticket) == CART_OK);
        } else {
            assert(requests[i].result == CART_ERR_QUOTA && !requests[i].ticket);
        }
    }
    assert(accepted == 2 && !stats()->active.reserved_bytes);
}

int main(void)
{
    test_profile();
    test_accounting();
    test_draining();
    test_independent_pools();
    test_capacity_and_overflow();
    test_shared_surface();
    test_concurrent_reservation();
    return 0;
}
