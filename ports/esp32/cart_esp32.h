#ifndef CARTOS_ESP32_H
#define CARTOS_ESP32_H

/* FreeRTOS primitives for the host and its modules, on any ESP32. Nothing here
 * knows a board. Devices do not shut down, so nothing can be taken apart. */
#include "cart_dir.h"
#include "cart_file.h"
#include "cart_host.h"
#include "cart_work.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <stdatomic.h>

/* ---- System HAL: the heap in internal memory, esp_timer and one mutex. Core
 * and each module with a thread get an instance of their own. ---- */
typedef struct {
    StaticSemaphore_t storage;
    SemaphoreHandle_t mu;
    TaskHandle_t      wake; /* notified by wake_host_fn, may be NULL */
} cart_esp32_hal_t;

void           cart_esp32_hal_init(cart_esp32_hal_t *h, TaskHandle_t wake);
cart_sys_hal_t cart_esp32_hal_interface(cart_esp32_hal_t *h);

/* ---- One task that keeps calling work(), see cart_work.h ---- */
typedef struct {
    uint32_t  (*work)(void *ctx);
    void       *ctx;
    TaskHandle_t task;
    atomic_uint_least32_t busy_us; /* spent in work(), wraps around */
} cart_esp32_worker_t;

cart_err_t cart_esp32_worker_start(cart_esp32_worker_t *w, const char *name, uint32_t stack_bytes,
                                   UBaseType_t priority, BaseType_t core, uint32_t (*work)(void *ctx), void *ctx);
void       cart_esp32_worker_notify(void *worker); /* any task, also before start */

/* ---- Files below one directory of a mounted FAT volume, which has no links.
 * Absolute paths, "..", and what FAT takes for a separator are refused. A file
 * belongs to one task at a time. ---- */
typedef struct {
    const char *root; /* borrowed, may change while nothing is open. NULL = no card */
    uint32_t    slowest_us; /* longest read so far */
    uint32_t    reading_us; /* all reads, wraps around */
} cart_esp32_files_t;

cart_file_api_t cart_esp32_files_interface(cart_esp32_files_t *f);
cart_dir_api_t  cart_esp32_dirs_interface(cart_esp32_files_t *f);

#endif /* CARTOS_ESP32_H */
