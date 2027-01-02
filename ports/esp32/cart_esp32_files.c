#include "cart_esp32_files.h"

#include "esp_timer.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- Paths ---- */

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

/* ---- Open files ---- */

/* Opens o->path. Once it was open it has to be the same file still. */
static cart_err_t open_fd(cart_esp32_open_t *o, bool again)
{
    const int fd = open(o->path, o->fresh ? O_RDWR : O_RDONLY);
    if (fd < 0) return error_of(errno);
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        (again && !o->fresh && ((uint32_t)st.st_size != o->size || st.st_mtime != o->mtime))) {
        (void)close(fd);
        return CART_ERR_IO;
    }
    o->fd = fd;
    o->size = (uint32_t)st.st_size; /* FAT32 ends at 4 GiB, off_t is signed */
    o->mtime = st.st_mtime;
    return CART_OK;
}

static void give_back(cart_esp32_open_t *o)
{
    free(o->path);
    o->path = NULL;
    o->fresh = false;
    atomic_store(&o->taken, false);
}

/* A place for one more, without a path yet. NULL if there is none. */
static cart_esp32_open_t *take_place(cart_esp32_files_t *f)
{
    for (uint32_t i = 0u; i < CART_ESP32_FILES_OPEN; ++i) {
        if (!atomic_exchange(&f->open[i].taken, true)) return &f->open[i];
    }
    return NULL;
}

static cart_err_t file_open(void *ctx, const char *uri, size_t len, void **out_file, uint64_t *out_size)
{
    cart_esp32_files_t *f = (cart_esp32_files_t *)ctx;
    cart_esp32_open_t *o = take_place(f);
    if (!o) return CART_ERR_BUSY;
    cart_err_t err;
    o->path = path_of(f, uri, len, false, &err);
    if (o->path) {
        err = CART_ERR_IO;
        if (cart_guard_enter(&f->guard)) {
            err = open_fd(o, false);
            cart_guard_leave(&f->guard);
        }
    }
    if (err != CART_OK) {
        give_back(o);
        return err;
    }
    *out_file = o;
    *out_size = o->size;
    return CART_OK;
}

static cart_err_t read_all(cart_esp32_open_t *o, uint64_t offset, void *dst, size_t n)
{
    /* Not pread(), which goes back to where it was, and that is slow on FAT. */
    if (lseek(o->fd, (off_t)offset, SEEK_SET) < 0) return CART_ERR_IO;
    uint8_t *p = (uint8_t *)dst;
    while (n > 0u) {
        const ssize_t got = read(o->fd, p, n);
        if (got <= 0) return CART_ERR_IO;
        p += got;
        n -= (size_t)got;
    }
    return CART_OK;
}

static cart_err_t file_read_at(void *ctx, void *file, uint64_t offset, void *dst, size_t n)
{
    cart_esp32_files_t *f = (cart_esp32_files_t *)ctx;
    cart_esp32_open_t *o = (cart_esp32_open_t *)file;
    if (offset > (uint64_t)INT32_MAX || !f->root || !cart_guard_enter(&f->guard)) return CART_ERR_IO;
    const int64_t start = esp_timer_get_time();
    cart_err_t err = o->fd >= 0 ? CART_OK : open_fd(o, true) == CART_OK ? CART_OK : CART_ERR_IO;
    if (err == CART_OK) err = read_all(o, offset, dst, n);
    const uint32_t took = (uint32_t)(esp_timer_get_time() - start);
    cart_guard_leave(&f->guard);
    if (took > f->slowest_us) f->slowest_us = took;
    f->reading_us += took;
    return err;
}

static void close_fd(cart_esp32_files_t *f, cart_esp32_open_t *o)
{
    if (o->fd < 0) return;
    const bool in = cart_guard_enter(&f->guard); /* closed in any case */
    (void)close(o->fd);
    if (in) cart_guard_leave(&f->guard);
    o->fd = -1;
}

static void file_close(void *ctx, void *file)
{
    close_fd((cart_esp32_files_t *)ctx, (cart_esp32_open_t *)file);
    give_back((cart_esp32_open_t *)file);
}

void cart_esp32_files_suspend(cart_esp32_files_t *f)
{
    for (uint32_t i = 0u; i < CART_ESP32_FILES_OPEN; ++i) {
        if (atomic_load(&f->open[i].taken)) close_fd(f, &f->open[i]);
    }
}

cart_file_api_t cart_esp32_files_interface(cart_esp32_files_t *f)
{
    return (cart_file_api_t){.ctx = f, .open = file_open, .read_at = file_read_at, .close = file_close};
}

/* ---- New files ---- */

static cart_err_t write_error(int err) { return err == ENOSPC ? CART_ERR_QUOTA : error_of(err); }

/* Every directory on the way to path, from the root on. */
static cart_err_t make_way(const cart_esp32_files_t *f, char *path)
{
    for (char *cut = strchr(path + strlen(f->root) + 1u, '/'); cut; cut = strchr(cut + 1, '/')) {
        *cut = '\0';
        const int rc = mkdir(path, 0777);
        const int why = errno;
        *cut = '/';
        if (rc != 0 && why != EEXIST) return write_error(why);
    }
    return CART_OK;
}

static cart_err_t store_create(void *ctx, const char *uri, size_t len, void **out_file)
{
    cart_esp32_files_t *f = (cart_esp32_files_t *)ctx;
    cart_esp32_open_t *o = take_place(f);
    if (!o) return CART_ERR_BUSY;
    cart_err_t err;
    o->path = path_of(f, uri, len, false, &err);
    if (o->path) {
        err = CART_ERR_IO;
        if (cart_guard_enter(&f->guard)) {
            err = make_way(f, o->path);
            if (err == CART_OK) {
                o->fd = open(o->path, O_RDWR | O_CREAT | O_TRUNC, 0666);
                if (o->fd < 0) err = write_error(errno);
            }
            cart_guard_leave(&f->guard);
        }
    }
    if (err != CART_OK) {
        give_back(o);
        return err;
    }
    o->fresh = true;
    *out_file = o;
    return CART_OK;
}

static cart_err_t write_all(const cart_esp32_open_t *o, uint64_t offset, const void *src, size_t n)
{
    if (lseek(o->fd, (off_t)offset, SEEK_SET) < 0) return CART_ERR_IO;
    const uint8_t *p = (const uint8_t *)src;
    while (n > 0u) {
        errno = ENOSPC; /* FAT writes less and says nothing when it is full */
        const ssize_t put = write(o->fd, p, n);
        if (put <= 0) return write_error(errno);
        p += put;
        n -= (size_t)put;
    }
    return CART_OK;
}

static cart_err_t store_write(void *ctx, void *file, uint64_t offset, const void *src, size_t n)
{
    cart_esp32_files_t *f = (cart_esp32_files_t *)ctx;
    cart_esp32_open_t *o = (cart_esp32_open_t *)file;
    if (offset > (uint64_t)INT32_MAX || !f->root || !cart_guard_enter(&f->guard)) return CART_ERR_IO;
    cart_err_t err = o->fd >= 0 ? CART_OK : open_fd(o, true);
    if (err == CART_OK) err = write_all(o, offset, src, n);
    cart_guard_leave(&f->guard);
    return err;
}

/* FAT does not rename over a file. A loss of power in between costs the old one
 * alone: the new one is complete under its first name, and made again. */
static cart_err_t settle(cart_esp32_open_t *o, const char *to)
{
    if (o->fd < 0 && open_fd(o, true) != CART_OK) return CART_ERR_IO;
    cart_err_t err = fsync(o->fd) == 0 ? CART_OK : write_error(errno);
    if (close(o->fd) != 0 && err == CART_OK) err = write_error(errno);
    o->fd = -1;
    if (err != CART_OK) return err;
    (void)unlink(to);
    return rename(o->path, to) == 0 ? CART_OK : write_error(errno);
}

static cart_err_t store_finish(void *ctx, void *file, const char *name, size_t len)
{
    cart_esp32_files_t *f = (cart_esp32_files_t *)ctx;
    cart_esp32_open_t *o = (cart_esp32_open_t *)file;
    cart_err_t err = CART_OK;
    char *to = name ? path_of(f, name, len, false, &err) : NULL;
    const bool in = f->root && cart_guard_enter(&f->guard);
    if (!in) err = CART_ERR_IO;
    if (to && in) err = settle(o, to);
    if (o->fd >= 0) (void)close(o->fd);
    o->fd = -1;
    if (in && (!name || err != CART_OK)) (void)unlink(o->path);
    if (in) cart_guard_leave(&f->guard);
    free(to);
    give_back(o);
    return err;
}

static cart_err_t store_remove(void *ctx, const char *uri, size_t len)
{
    const cart_esp32_files_t *f = (const cart_esp32_files_t *)ctx;
    cart_err_t err;
    char *path = path_of(f, uri, len, false, &err);
    if (!path) return err;
    err = CART_ERR_IO;
    if (cart_guard_enter(&f->guard)) {
        err = unlink(path) == 0 || rmdir(path) == 0 ? CART_OK : error_of(errno);
        cart_guard_leave(&f->guard);
    }
    free(path);
    return err;
}

cart_store_api_t cart_esp32_store_interface(cart_esp32_files_t *f)
{
    return (cart_store_api_t){
        .ctx = f, .create = store_create, .write_at = store_write, .finish = store_finish, .remove = store_remove
    };
}

/* ---- Directories ---- */

static bool entry_is_dir(const char *dir_path, const struct dirent *e)
{
#ifdef DT_DIR
    if (e->d_type == DT_DIR) return true;
#ifdef DT_UNKNOWN
    if (e->d_type != DT_UNKNOWN) return false;
#else
    (void)dir_path;
    return false;
#endif
#endif
#if !defined(DT_DIR) || defined(DT_UNKNOWN)
    const size_t dir_len = strlen(dir_path), name_len = strlen(e->d_name);
    char *full = (char *)malloc(dir_len + name_len + 2u);
    if (!full) return false;
    memcpy(full, dir_path, dir_len);
    full[dir_len] = '/';
    memcpy(full + dir_len + 1u, e->d_name, name_len + 1u);
    struct stat st;
    const bool is_dir = stat(full, &st) == 0 && S_ISDIR(st.st_mode);
    free(full);
    return is_dir;
#endif
}

static cart_err_t dir_scan(void *ctx, const char *uri, size_t len,
                           bool (*each)(void *to, const char *name, bool is_dir), void *to)
{
    const cart_esp32_files_t *f = (const cart_esp32_files_t *)ctx;
    cart_err_t err;
    char *path = path_of(f, uri, len, true, &err);
    if (!path) return err;
    if (!cart_guard_enter(&f->guard)) {
        free(path);
        return CART_ERR_IO;
    }
    DIR *dir = opendir(path);
    if (!dir) {
        err = error_of(errno);
        free(path);
        cart_guard_leave(&f->guard);
        return err;
    }
    for (;;) {
        errno = 0;
        const struct dirent *e = readdir(dir);
        if (!e) {
            if (errno != 0) err = CART_ERR_IO;
            break;
        }
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        if (!each(to, e->d_name, entry_is_dir(path, e))) break;
    }
    (void)closedir(dir);
    free(path);
    cart_guard_leave(&f->guard);
    return err;
}

cart_dir_api_t cart_esp32_dirs_interface(cart_esp32_files_t *f)
{
    return (cart_dir_api_t){.ctx = f, .scan = dir_scan};
}
