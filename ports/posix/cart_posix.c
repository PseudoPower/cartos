#include "cart_posix.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* A failing mutex means corrupted memory or a programming error. */
static void must(int rc)
{
    if (rc != 0) abort();
}

/* ---- HAL ---- */

static void *hal_alloc(void *ctx, size_t size) { (void)ctx; return malloc(size); }
static void hal_free(void *ctx, void *ptr) { (void)ctx; free(ptr); }
static void hal_lock(void *ctx) { must(pthread_mutex_lock(&((cart_posix_hal_t *)ctx)->mu)); }
static void hal_unlock(void *ctx) { must(pthread_mutex_unlock(&((cart_posix_hal_t *)ctx)->mu)); }

static uint64_t hal_now(void *ctx)
{
    (void)ctx;
    struct timespec t;
    must(clock_gettime(CLOCK_MONOTONIC, &t));
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

static void hal_wake(void *ctx)
{
    const cart_posix_hal_t *h = (const cart_posix_hal_t *)ctx;
    if (h->wake) h->wake(h->wake_ctx);
}

cart_err_t cart_posix_hal_init(cart_posix_hal_t *h, void (*wake)(void *ctx), void *wake_ctx)
{
    h->wake = wake;
    h->wake_ctx = wake_ctx;
    return pthread_mutex_init(&h->mu, NULL) == 0 ? CART_OK : CART_ERR_NOMEM;
}

void cart_posix_hal_deinit(cart_posix_hal_t *h) { must(pthread_mutex_destroy(&h->mu)); }

cart_sys_hal_t cart_posix_hal_interface(cart_posix_hal_t *h)
{
    return (cart_sys_hal_t){
        .ctx = h, .alloc_fn = hal_alloc, .free_fn = hal_free, .now_us = hal_now,
        .lock_fn = hal_lock, .unlock_fn = hal_unlock, .wake_host_fn = hal_wake
    };
}

/* ---- Worker ---- */

static void wait_us(cart_worker_t *w, uint32_t us)
{
#ifdef __APPLE__
    const struct timespec t = {(time_t)(us / 1000000u), (long)(us % 1000000u) * 1000L};
    const int rc = pthread_cond_timedwait_relative_np(&w->cond, &w->mu, &t);
#else
    struct timespec t;
    must(clock_gettime(CLOCK_MONOTONIC, &t));
    t.tv_nsec += (long)(us % 1000000u) * 1000L;
    t.tv_sec += (time_t)(us / 1000000u) + t.tv_nsec / 1000000000L;
    t.tv_nsec %= 1000000000L;
    const int rc = pthread_cond_timedwait(&w->cond, &w->mu, &t);
#endif
    if (rc != ETIMEDOUT) must(rc);
}

static void *worker_main(void *arg)
{
    cart_worker_t *w = (cart_worker_t *)arg;
    must(pthread_mutex_lock(&w->mu));
    while (!w->stop) {
        w->poked = false;
        must(pthread_mutex_unlock(&w->mu));
        const uint32_t wait = w->work(w->ctx);
        must(pthread_mutex_lock(&w->mu));
        /* A notification during work() means its answer is out of date. */
        if (w->poked || w->stop || wait == CART_WORK_NOW) continue;
        if (wait == CART_WORK_IDLE) {
            while (!w->poked && !w->stop) must(pthread_cond_wait(&w->cond, &w->mu));
        } else {
            wait_us(w, wait);
        }
    }
    must(pthread_mutex_unlock(&w->mu));
    return NULL;
}

cart_err_t cart_worker_init(cart_worker_t *w)
{
    memset(w, 0, sizeof(*w));
    if (pthread_mutex_init(&w->mu, NULL) != 0) return CART_ERR_NOMEM;
    pthread_condattr_t attr;
    int rc = pthread_condattr_init(&attr);
    if (rc == 0) {
#ifndef __APPLE__
        rc = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
#endif
        if (rc == 0) rc = pthread_cond_init(&w->cond, &attr);
        must(pthread_condattr_destroy(&attr));
    }
    if (rc == 0) return CART_OK;
    must(pthread_mutex_destroy(&w->mu));
    return CART_ERR_NOMEM;
}

cart_err_t cart_worker_start(cart_worker_t *w, uint32_t (*work)(void *ctx), void *ctx)
{
    if (w->running) return CART_ERR_BUSY;
    w->work = work;
    w->ctx = ctx;
    w->stop = false;
    if (pthread_create(&w->thread, NULL, worker_main, w) != 0) return CART_ERR_NOMEM;
    w->running = true;
    return CART_OK;
}

void cart_worker_notify(void *worker)
{
    cart_worker_t *w = (cart_worker_t *)worker;
    must(pthread_mutex_lock(&w->mu));
    w->poked = true;
    must(pthread_cond_signal(&w->cond));
    must(pthread_mutex_unlock(&w->mu));
}

void cart_worker_stop(cart_worker_t *w)
{
    if (!w->running) return;
    must(pthread_mutex_lock(&w->mu));
    w->stop = true;
    must(pthread_cond_signal(&w->cond));
    must(pthread_mutex_unlock(&w->mu));
    must(pthread_join(w->thread, NULL));
    w->running = false;
}

void cart_worker_deinit(cart_worker_t *w)
{
    cart_worker_stop(w);
    must(pthread_cond_destroy(&w->cond));
    must(pthread_mutex_destroy(&w->mu));
}

/* ---- Files ---- */

#define PATH_LIMIT 1024u

static cart_err_t open_error(int err)
{
    switch (err) {
    case ENOENT:
    case ENOTDIR: return CART_ERR_NOT_FOUND;
    case ELOOP:
    case EACCES:
    case EPERM:   return CART_ERR_DENIED;
    default:      return CART_ERR_IO;
    }
}

/* Walks one component at a time, so a link cannot be swapped in behind a check.
 * O_DIRECTORY on a link reports ENOTDIR on some systems; fstatat tells them apart. */
static int open_below(int root, char *path, cart_err_t *out_err)
{
    int dir = dup(root);
    char *part = path;
    *out_err = CART_ERR_IO;
    while (dir >= 0) {
        char *slash = strchr(part, '/');
        if (slash) *slash = '\0';
        if (part[0] == '\0' || strcmp(part, ".") == 0 || strcmp(part, "..") == 0) {
            *out_err = CART_ERR_DENIED;
            break;
        }
        const int flags = O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK | (slash ? O_DIRECTORY : 0);
        const int next = openat(dir, part, flags);
        if (next < 0) {
            struct stat st;
            *out_err = open_error(errno);
            if (fstatat(dir, part, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode)) {
                *out_err = CART_ERR_DENIED;
            }
            break;
        }
        (void)close(dir);
        dir = next;
        if (!slash) return dir;
        part = slash + 1;
    }
    if (dir >= 0) (void)close(dir);
    return -1;
}

static void *from_fd(int fd) { return (void *)((intptr_t)fd + 1); } /* never NULL */
static int to_fd(const void *file) { return (int)((intptr_t)file - 1); }

/* As open_below, for a uri that is not terminated. */
static int open_uri(const cart_posix_files_t *f, const char *uri, size_t len, cart_err_t *out_err)
{
    *out_err = CART_ERR_INVALID;
    if (len == 0u || len >= PATH_LIMIT || memchr(uri, '\0', len)) return -1;
    char *path = (char *)malloc(len + 1u);
    *out_err = CART_ERR_NOMEM;
    if (!path) return -1;
    memcpy(path, uri, len);
    path[len] = '\0';
    const int fd = open_below(f->root, path, out_err);
    free(path);
    return fd;
}

static cart_err_t file_open(void *ctx, const char *uri, size_t len, void **out_file, uint64_t *out_size)
{
    const cart_posix_files_t *f = (const cart_posix_files_t *)ctx;
    cart_err_t err;
    const int fd = open_uri(f, uri, len, &err);
    if (fd < 0) return err;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        (void)close(fd);
        return CART_ERR_IO;
    }
    *out_file = from_fd(fd);
    *out_size = (uint64_t)st.st_size;
    return CART_OK;
}

static cart_err_t file_read_at(void *ctx, void *file, uint64_t offset, void *dst, size_t n)
{
    (void)ctx;
    uint8_t *p = (uint8_t *)dst;
    while (n > 0u) {
        if (offset > (uint64_t)INT64_MAX) return CART_ERR_IO;
        const ssize_t got = pread(to_fd(file), p, n, (off_t)offset);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return CART_ERR_IO;
        p += got;
        offset += (uint64_t)got;
        n -= (size_t)got;
    }
    return CART_OK;
}

static void file_close(void *ctx, void *file)
{
    (void)ctx;
    (void)close(to_fd(file));
}

cart_err_t cart_posix_files_init(cart_posix_files_t *f, const char *directory)
{
    f->root = open(directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    return f->root >= 0 ? CART_OK : open_error(errno);
}

void cart_posix_files_deinit(cart_posix_files_t *f)
{
    if (f->root >= 0) (void)close(f->root);
    f->root = -1;
}

cart_file_api_t cart_posix_files_interface(cart_posix_files_t *f)
{
    return (cart_file_api_t){.ctx = f, .open = file_open, .read_at = file_read_at, .close = file_close};
}

static cart_err_t dir_scan(void *ctx, const char *uri, size_t len,
                           bool (*each)(void *to, const char *name, bool is_dir), void *to)
{
    const cart_posix_files_t *f = (const cart_posix_files_t *)ctx;
    cart_err_t err = CART_OK;
    /* "." is opened anew, so that scans have independent offsets. */
    const int fd = len == 0u ? openat(f->root, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC)
                             : open_uri(f, uri, len, &err);
    if (fd < 0) return err != CART_OK ? err : open_error(errno);
    err = CART_OK;
    DIR *dir = fdopendir(fd);
    if (!dir) {
        err = errno == ENOTDIR ? CART_ERR_NOT_FOUND : CART_ERR_IO;
        (void)close(fd);
        return err;
    }
    for (;;) {
        errno = 0;
        const struct dirent *e = readdir(dir);
        if (!e) {
            if (errno != 0) err = CART_ERR_IO;
            break;
        }
        struct stat st;
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 ||
            fstatat(fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !(S_ISREG(st.st_mode) || S_ISDIR(st.st_mode))) {
            continue;
        }
        if (!each(to, e->d_name, S_ISDIR(st.st_mode))) break;
    }
    (void)closedir(dir);
    return err;
}

cart_dir_api_t cart_posix_dirs_interface(cart_posix_files_t *f)
{
    return (cart_dir_api_t){.ctx = f, .scan = dir_scan};
}

/* ---- New files ---- */

typedef struct {
    int  fd;
    char path[];
} new_file_t;

static cart_err_t write_error(int err) { return err == ENOSPC || err == EDQUOT ? CART_ERR_QUOTA : open_error(err); }

/* The directory path is in, with *leaf the rest of it. Cuts path up. */
static int open_parent(const cart_posix_files_t *f, char *path, bool make, char **leaf, cart_err_t *err)
{
    int dir = dup(f->root);
    *leaf = path;
    *err = CART_ERR_IO;
    while (dir >= 0) {
        char *slash = strchr(*leaf, '/');
        if (slash) *slash = '\0';
        if ((*leaf)[0] == '\0' || strcmp(*leaf, ".") == 0 || strcmp(*leaf, "..") == 0) {
            *err = CART_ERR_DENIED;
            break;
        }
        if (!slash) return dir;
        if (make && mkdirat(dir, *leaf, 0777) != 0 && errno != EEXIST) {
            *err = write_error(errno);
            break;
        }
        const int next = openat(dir, *leaf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (next < 0) {
            *err = open_error(errno);
            break;
        }
        (void)close(dir);
        dir = next;
        *leaf = slash + 1;
    }
    if (dir >= 0) (void)close(dir);
    return -1;
}

/* A copy to cut up, NULL if it is no path. */
static char *copy_path(const char *path, size_t len)
{
    if (len == 0u || len >= PATH_LIMIT || memchr(path, '\0', len)) return NULL;
    char *own = (char *)malloc(len + 1u);
    if (!own) return NULL;
    memcpy(own, path, len);
    own[len] = '\0';
    return own;
}

static cart_err_t store_remove(void *ctx, const char *path, size_t len)
{
    char *own = copy_path(path, len), *leaf = NULL;
    if (!own) return CART_ERR_INVALID;
    cart_err_t err;
    const int dir = open_parent((const cart_posix_files_t *)ctx, own, false, &leaf, &err);
    if (dir >= 0) {
        err = unlinkat(dir, leaf, 0) == 0 || unlinkat(dir, leaf, AT_REMOVEDIR) == 0 ? CART_OK : open_error(errno);
        (void)close(dir);
    }
    free(own);
    return err;
}

static cart_err_t store_create(void *ctx, const char *path, size_t len, void **out_file)
{
    char *own = copy_path(path, len), *leaf = NULL;
    if (!own) return CART_ERR_INVALID;
    new_file_t *n = (new_file_t *)malloc(sizeof(*n) + len + 1u);
    if (!n) {
        free(own);
        return CART_ERR_NOMEM;
    }
    memcpy(n->path, own, len + 1u);
    cart_err_t err;
    const int dir = open_parent((const cart_posix_files_t *)ctx, own, true, &leaf, &err);
    if (dir >= 0) {
        n->fd = openat(dir, leaf, O_RDWR | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0666);
        err = n->fd >= 0 ? CART_OK : write_error(errno);
        (void)close(dir);
    }
    if (err == CART_OK) *out_file = n;
    else free(n);
    free(own);
    return err;
}

static cart_err_t store_write(void *ctx, void *file, uint64_t offset, const void *src, size_t n)
{
    (void)ctx;
    const uint8_t *p = (const uint8_t *)src;
    while (n > 0u) {
        const ssize_t put = pwrite(((const new_file_t *)file)->fd, p, n, (off_t)offset);
        if (put < 0 && errno == EINTR) continue;
        if (put <= 0) return write_error(errno);
        p += put;
        n -= (size_t)put;
        offset += (uint64_t)put;
    }
    return CART_OK;
}

static cart_err_t rename_to(const cart_posix_files_t *f, char *from, char *to)
{
    char *la = NULL, *lb = NULL;
    cart_err_t err;
    const int da = open_parent(f, from, false, &la, &err);
    if (da < 0) return err;
    const int db = open_parent(f, to, false, &lb, &err);
    if (db >= 0) {
        err = renameat(da, la, db, lb) == 0 ? CART_OK : write_error(errno);
        if (err == CART_OK) (void)fsync(db);
        (void)close(db);
    }
    (void)close(da);
    return err;
}

static cart_err_t store_finish(void *ctx, void *file, const char *name, size_t len)
{
    new_file_t *n = (new_file_t *)file;
    cart_err_t err = !name || fsync(n->fd) == 0 ? CART_OK : write_error(errno);
    if (close(n->fd) != 0 && name && err == CART_OK) err = write_error(errno);
    if (name && err == CART_OK) {
        char *from = copy_path(n->path, strlen(n->path)), *to = copy_path(name, len);
        err = from && to ? rename_to((const cart_posix_files_t *)ctx, from, to) : CART_ERR_INVALID;
        free(from);
        free(to);
    }
    if (!name || err != CART_OK) (void)store_remove(ctx, n->path, strlen(n->path));
    free(n);
    return err;
}

cart_store_api_t cart_posix_store_interface(cart_posix_files_t *f)
{
    return (cart_store_api_t){
        .ctx = f, .create = store_create, .write_at = store_write, .finish = store_finish, .remove = store_remove
    };
}

static int by_name(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

cart_err_t cart_posix_scan_carts(const cart_posix_files_t *f, char (*names)[CART_POSIX_NAME_MAX],
                                 size_t cap, size_t *count)
{
    if (!f || !names || !count) return CART_ERR_INVALID;
    *count = 0u;
    /* Reopen "." so that scans have independent directory offsets. */
    const int fd = openat(f->root, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return open_error(errno);
    DIR *dir = fdopendir(fd);
    if (!dir) {
        (void)close(fd);
        return CART_ERR_IO;
    }
    cart_err_t err = CART_OK;
    size_t n = 0u;
    for (;;) {
        errno = 0;
        const struct dirent *e = readdir(dir);
        if (!e) {
            if (errno) err = CART_ERR_IO;
            break;
        }
        const char *s = e->d_name;
        const size_t len = strlen(s);
        if (*s == '.' || len <= 5u || strcmp(s + len - 5u, ".cart") != 0) continue;
        struct stat st;
        if (fstatat(fd, s, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode)) continue;
        if (n >= cap || len >= CART_POSIX_NAME_MAX) {
            err = CART_ERR_OVERFLOW;
            break;
        }
        memcpy(names[n++], s, len + 1u);
    }
    (void)closedir(dir);
    if (err != CART_OK) return err;
    qsort(names, n, sizeof(*names), by_name);
    *count = n;
    return CART_OK;
}
