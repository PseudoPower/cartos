#include "cart_esp32.h"

#include "esp_heap_caps.h"
#include "esp_timer.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- HAL ---- */

static void *hal_alloc(void *ctx, size_t size)
{
    (void)ctx;
    return heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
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
        const int64_t start = esp_timer_get_time();
        const uint32_t wait = w->work(w->ctx);
        atomic_fetch_add(&w->busy_us, (uint_least32_t)(esp_timer_get_time() - start));
        /* A notification during work() is still there and ends the wait at once. */
        const TickType_t ticks = wait == CART_WORK_IDLE ? portMAX_DELAY
                               : (TickType_t)(((uint64_t)wait * configTICK_RATE_HZ + 999999u) / 1000000u);
        (void)ulTaskNotifyTake(pdTRUE, ticks);
    }
}

cart_err_t cart_esp32_worker_start(cart_esp32_worker_t *w, const char *name, uint32_t stack_bytes,
                                   UBaseType_t priority, BaseType_t core, uint32_t (*work)(void *ctx), void *ctx)
{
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

/* ---- Files ---- */

#define PATH_LIMIT 1024u

static cart_err_t error_of(int err)
{
    return err == ENOENT || err == ENOTDIR ? CART_ERR_NOT_FOUND : err == EACCES ? CART_ERR_DENIED : CART_ERR_IO;
}

static bool part_ok(const char *s, size_t n)
{
    return n != 0u && !(n == 1u && s[0] == '.') && !(n == 2u && s[0] == '.' && s[1] == '.');
}

/* The path on the volume, to be freed. NULL with the reason in *err. */
static char *path_of(const cart_esp32_files_t *f, const char *uri, size_t len, bool top_ok, cart_err_t *err)
{
    *err = CART_ERR_INVALID;
    if ((len == 0u && !top_ok) || len >= PATH_LIMIT) return NULL;
    *err = CART_ERR_IO;
    if (!f->root) return NULL;
    *err = CART_ERR_DENIED;
    size_t from = 0u;
    for (size_t i = 0u; i <= len && len != 0u; ++i) {
        if (i < len && uri[i] != '/') {
            if ((unsigned char)uri[i] < 0x20u || uri[i] == '\\' || uri[i] == ':') return NULL;
            continue;
        }
        if (!part_ok(uri + from, i - from)) return NULL;
        from = i + 1u;
    }
    const size_t root = strlen(f->root);
    char *path = (char *)malloc(root + len + 2u);
    *err = path ? CART_OK : CART_ERR_NOMEM;
    if (!path) return NULL;
    memcpy(path, f->root, root);
    size_t n = root;
    if (len != 0u) path[n++] = '/';
    memcpy(path + n, uri, len);
    path[n + len] = '\0';
    return path;
}

static void *from_fd(int fd) { return (void *)((intptr_t)fd + 1); } /* never NULL */
static int to_fd(const void *file) { return (int)((intptr_t)file - 1); }

static cart_err_t file_open(void *ctx, const char *uri, size_t len, void **out_file, uint64_t *out_size)
{
    cart_err_t err;
    char *path = path_of((const cart_esp32_files_t *)ctx, uri, len, false, &err);
    if (!path) return err;
    const int fd = open(path, O_RDONLY);
    if (fd < 0) err = error_of(errno);
    free(path);
    if (fd < 0) return err;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        (void)close(fd);
        return CART_ERR_IO;
    }
    *out_file = from_fd(fd);
    *out_size = (uint64_t)(uint32_t)st.st_size; /* FAT32 ends at 4 GiB, off_t is signed */
    return CART_OK;
}

static cart_err_t file_read_at(void *ctx, void *file, uint64_t offset, void *dst, size_t n)
{
    cart_esp32_files_t *f = (cart_esp32_files_t *)ctx;
    const int64_t start = esp_timer_get_time();
    if (offset > (uint64_t)INT32_MAX) return CART_ERR_IO;
    /* Not pread(), which goes back to where it was, and that is slow on FAT. */
    if (lseek(to_fd(file), (off_t)offset, SEEK_SET) < 0) return CART_ERR_IO;
    uint8_t *p = (uint8_t *)dst;
    while (n > 0u) {
        const ssize_t got = read(to_fd(file), p, n);
        if (got <= 0) return CART_ERR_IO;
        p += got;
        n -= (size_t)got;
    }
    const uint32_t took = (uint32_t)(esp_timer_get_time() - start);
    if (took > f->slowest_us) f->slowest_us = took;
    f->reading_us += took;
    return CART_OK;
}

static void file_close(void *ctx, void *file)
{
    (void)ctx;
    (void)close(to_fd(file));
}

cart_file_api_t cart_esp32_files_interface(cart_esp32_files_t *f)
{
    return (cart_file_api_t){.ctx = f, .open = file_open, .read_at = file_read_at, .close = file_close};
}

static cart_err_t dir_scan(void *ctx, const char *uri, size_t len,
                           bool (*each)(void *to, const char *name, bool is_dir), void *to)
{
    cart_err_t err;
    char *path = path_of((const cart_esp32_files_t *)ctx, uri, len, true, &err);
    if (!path) return err;
    DIR *dir = opendir(path);
    if (!dir) err = error_of(errno);
    free(path);
    if (!dir) return err;
    for (;;) {
        errno = 0;
        const struct dirent *e = readdir(dir);
        if (!e) {
            if (errno != 0) err = CART_ERR_IO;
            break;
        }
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        if (!each(to, e->d_name, e->d_type == DT_DIR)) break;
    }
    (void)closedir(dir);
    return err;
}

cart_dir_api_t cart_esp32_dirs_interface(cart_esp32_files_t *f)
{
    return (cart_dir_api_t){.ctx = f, .scan = dir_scan};
}
