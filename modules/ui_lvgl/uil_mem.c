#include "uil_mem.h"

#include "lvgl.h"

#include <stddef.h>
#include <string.h>

/* Aligned like max_align_t, but not as large: that takes 32 bytes on x86-64. */
typedef struct {
    _Alignas(max_align_t) size_t size;
    bool app;
} block_t;
_Static_assert(sizeof(block_t) <= 16u, "node_cost() counts on small headers");

/* LVGL has one global heap interface, hence one global here. */

static struct {
    cart_sys_hal_t sys;
    size_t         used[2];
    bool           app;
} mem;

void uil_mem_begin(const cart_sys_hal_t *sys)
{
    memset(&mem, 0, sizeof(mem));
    mem.sys = *sys;
}

void uil_mem_end(void) { memset(&mem, 0, sizeof(mem)); }

bool uil_mem_for_app(bool on)
{
    const bool was = mem.app;
    mem.app = on;
    return was;
}

size_t uil_mem_used(bool app) { return mem.used[app ? 1 : 0]; }

/* LVGL declares these only for its own sources. */
void *lv_malloc_core(size_t size);
void *lv_realloc_core(void *p, size_t new_size);
void  lv_free_core(void *p);
void  lv_mem_monitor_core(lv_mem_monitor_t *mon);
lv_result_t lv_mem_test_core(void);

static void *allocate(size_t size, bool app)
{
    if (size > SIZE_MAX - sizeof(block_t)) return NULL;
    block_t *b = (block_t *)mem.sys.alloc_fn(mem.sys.ctx, sizeof(*b) + size);
    if (!b) return NULL;
    b->size = size;
    b->app = app;
    mem.used[app ? 1 : 0] += sizeof(*b) + size;
    return b + 1;
}

void *lv_malloc_core(size_t size) { return allocate(size, mem.app); }

void lv_free_core(void *p)
{
    block_t *b = (block_t *)p - 1;
    mem.used[b->app ? 1 : 0] -= sizeof(*b) + b->size;
    mem.sys.free_fn(mem.sys.ctx, b);
}

void *lv_realloc_core(void *p, size_t new_size)
{
    if (!p) return lv_malloc_core(new_size);
    const block_t *old = (const block_t *)p - 1;
    void *q = allocate(new_size, old->app); /* stays with its first owner */
    if (!q) return NULL;
    memcpy(q, p, old->size < new_size ? old->size : new_size);
    lv_free_core(p);
    return q;
}

void lv_mem_init(void) {}
void lv_mem_deinit(void) {}
lv_mem_pool_t lv_mem_add_pool(void *p, size_t bytes) { (void)p; (void)bytes; return NULL; }
void lv_mem_remove_pool(lv_mem_pool_t pool) { (void)pool; }
void lv_mem_monitor_core(lv_mem_monitor_t *mon) { (void)mon; }
lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }
