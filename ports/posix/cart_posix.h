#ifndef CARTOS_POSIX_H
#define CARTOS_POSIX_H

/* macOS and Linux primitives for the host and its modules. */
#include "cart_dir.h"
#include "cart_file.h"
#include "cart_store.h"
#include "cart_host.h"
#include "cart_work.h"

#include <pthread.h>

/* ---- System HAL: malloc, monotonic clock and one mutex. Core and each module
 * get an instance of their own, so nobody waits for somebody else's lock. ---- */
typedef struct {
    pthread_mutex_t mu;
    void          (*wake)(void *ctx); /* becomes wake_host_fn, may be NULL */
    void           *wake_ctx;
} cart_posix_hal_t;

cart_err_t     cart_posix_hal_init(cart_posix_hal_t *h, void (*wake)(void *ctx), void *wake_ctx);
void           cart_posix_hal_deinit(cart_posix_hal_t *h);
cart_sys_hal_t cart_posix_hal_interface(cart_posix_hal_t *h);

/* ---- One thread that keeps calling work(). It returns how many microseconds
 * may pass before the next call: 0 = at once, CART_WORK_IDLE = until notified. ---- */
typedef struct {
    uint32_t      (*work)(void *ctx);
    void           *ctx;
    pthread_t       thread;
    pthread_mutex_t mu;
    pthread_cond_t  cond;
    bool            poked;
    bool            stop;
    bool            running;
} cart_worker_t;

cart_err_t cart_worker_start(cart_worker_t *w, uint32_t (*work)(void *ctx), void *ctx);
void       cart_worker_notify(void *worker); /* any thread, also before start and after stop */
void       cart_worker_stop(cart_worker_t *w); /* returns after the thread is gone */
/* Notify needs the lock from the moment a module can call it. */
cart_err_t cart_worker_init(cart_worker_t *w);
void       cart_worker_deinit(cart_worker_t *w);

/* ---- Files below one directory. Absolute paths, "..", and symbolic links
 * anywhere on the way are refused. ---- */
typedef struct {
    int root; /* descriptor of the directory */
} cart_posix_files_t;

cart_err_t      cart_posix_files_init(cart_posix_files_t *f, const char *directory);
void            cart_posix_files_deinit(cart_posix_files_t *f);
cart_file_api_t cart_posix_files_interface(cart_posix_files_t *f);
cart_dir_api_t  cart_posix_dirs_interface(cart_posix_files_t *f);
cart_store_api_t cart_posix_store_interface(cart_posix_files_t *f);

/* Sorted non-hidden regular files. No partial results on overflow. */
#define CART_POSIX_NAME_MAX 256u
cart_err_t cart_posix_scan_carts(const cart_posix_files_t *f, char (*names)[CART_POSIX_NAME_MAX],
                                 size_t cap, size_t *count);

#endif /* CARTOS_POSIX_H */
