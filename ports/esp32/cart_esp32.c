#include "cart_esp32.h"

#include "esp_heap_caps.h"
#include "esp_timer.h"

/* ---- HAL ---- */

static void *hal_alloc(void *ctx, size_t size)
{
    const cart_esp32_hal_t *h = (const cart_esp32_hal_t *)ctx;
    const bool outside = h->psram_from != 0u && size >= h->psram_from;
    return heap_caps_malloc(size, (outside ? MALLOC_CAP_SPIRAM : MALLOC_CAP_INTERNAL) | MALLOC_CAP_8BIT);
}

static void hal_free(void *ctx, void *ptr) { (void)ctx; heap_caps_free(ptr); }
static uint64_t hal_now(void *ctx) { (void)ctx; return (uint64_t)esp_timer_get_time(); }
static void hal_lock(void *ctx) { (void)xSemaphoreTake(((cart_esp32_hal_t *)ctx)->mu, portMAX_DELAY); }
static void hal_unlock(void *ctx) { (void)xSemaphoreGive(((cart_esp32_hal_t *)ctx)->mu); }

static void hal_wake(void *ctx)
{
    const cart_esp32_hal_t *h = (const cart_esp32_hal_t *)ctx;
    if (h->wake) xTaskNotifyGive(h->wake);
}

void cart_esp32_hal_init(cart_esp32_hal_t *h, TaskHandle_t wake)
{
    h->mu = xSemaphoreCreateMutexStatic(&h->storage);
    h->wake = wake;
    h->psram_from = 0u;
}

cart_sys_hal_t cart_esp32_hal_interface(cart_esp32_hal_t *h)
{
    return (cart_sys_hal_t){
        .ctx = h, .alloc_fn = hal_alloc, .free_fn = hal_free, .now_us = hal_now,
        .lock_fn = hal_lock, .unlock_fn = hal_unlock, .wake_host_fn = hal_wake
    };
}

/* ---- Worker ---- */

static void worker_main(void *arg)
{
    cart_esp32_worker_t *w = (cart_esp32_worker_t *)arg;
    for (;;) {
        (void)xSemaphoreTake(w->turn, portMAX_DELAY);
        const int64_t start = esp_timer_get_time();
        const uint32_t wait = w->work(w->ctx);
        atomic_fetch_add(&w->busy_us, (uint_least32_t)(esp_timer_get_time() - start));
        (void)xSemaphoreGive(w->turn);
        /* A notification during work() is still there and ends the wait at once. */
        const TickType_t ticks = wait == CART_WORK_IDLE ? portMAX_DELAY
                               : (TickType_t)(((uint64_t)wait * configTICK_RATE_HZ + 999999u) / 1000000u);
        (void)ulTaskNotifyTake(pdTRUE, ticks);
    }
}

cart_err_t cart_esp32_worker_start(cart_esp32_worker_t *w, const char *name, uint32_t stack_bytes,
                                   UBaseType_t priority, BaseType_t core, uint32_t (*work)(void *ctx), void *ctx)
{
    w->turn = xSemaphoreCreateMutexStatic(&w->storage);
    w->work = work;
    w->ctx = ctx;
    return xTaskCreatePinnedToCore(worker_main, name, stack_bytes, w, priority, &w->task, core) == pdPASS
           ? CART_OK : CART_ERR_NOMEM;
}

void cart_esp32_worker_notify(void *worker)
{
    const cart_esp32_worker_t *w = (const cart_esp32_worker_t *)worker;
    if (w->task) xTaskNotifyGive(w->task); /* before start, the first round sees it all */
}

bool cart_esp32_worker_pause(cart_esp32_worker_t *w, TickType_t wait) { return xSemaphoreTake(w->turn, wait) == pdTRUE; }
void cart_esp32_worker_resume(cart_esp32_worker_t *w) { (void)xSemaphoreGive(w->turn); }
