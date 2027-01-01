#ifndef CARTOS_ESP32_H
#define CARTOS_ESP32_H

/* FreeRTOS primitives for the host and its modules, on any ESP32. Nothing here
 * knows a board. Devices do not shut down, so nothing can be taken apart. */
#include "cart_esp32_files.h"
#include "cart_host.h"
#include "cart_work.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <stdatomic.h>

/* ---- System HAL: the heap, esp_timer and one mutex. Core
 * and each module with a thread get an instance of their own. ---- */
typedef struct {
    StaticSemaphore_t storage;
    SemaphoreHandle_t mu;
    TaskHandle_t      wake; /* notified by wake_host_fn, may be NULL */
    size_t            psram_from; /* set after init: blocks of at least this many bytes come from PSRAM and
                                     fail when that is full. 0 = all from internal memory */
} cart_esp32_hal_t;

void           cart_esp32_hal_init(cart_esp32_hal_t *h, TaskHandle_t wake);
cart_sys_hal_t cart_esp32_hal_interface(cart_esp32_hal_t *h);

/* ---- One task that keeps calling work(), see cart_work.h ---- */
typedef struct {
    uint32_t  (*work)(void *ctx);
    void       *ctx;
    TaskHandle_t task;
    atomic_uint_least32_t busy_us; /* spent in work(), wraps around */
    StaticSemaphore_t storage;
    SemaphoreHandle_t turn; /* held during work() */
} cart_esp32_worker_t;

cart_err_t cart_esp32_worker_start(cart_esp32_worker_t *w, const char *name, uint32_t stack_bytes,
                                   UBaseType_t priority, BaseType_t core, uint32_t (*work)(void *ctx), void *ctx);
void       cart_esp32_worker_notify(void *worker); /* any task, also before start */
/* Waits for work() to return and keeps it from being called until resume, by
 * the same task. False if it did not return in time. */
bool       cart_esp32_worker_pause(cart_esp32_worker_t *w, TickType_t wait);
void       cart_esp32_worker_resume(cart_esp32_worker_t *w);

#endif /* CARTOS_ESP32_H */
