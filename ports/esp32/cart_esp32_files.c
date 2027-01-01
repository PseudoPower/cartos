#include "cart_esp32_files.h"

#include "esp_timer.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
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
    const int fd = open(o->path, O_RDONLY);
    if (fd < 0) return error_of(errno);
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        (again && ((uint32_t)st.st_size != o->size || st.st_mtime != o->mtime))) {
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
    atomic_store(&o->taken, false);
}

static cart_err_t file_open(void *ctx, const char *uri, size_t len, void **out_file, uint64_t *out_size)
{
    cart_esp32_files_t *f = (cart_esp32_files_t *)ctx;
    cart_esp32_open_t *o = NULL;
    for (uint32_t i = 0u; i < CART_ESP32_FILES_OPEN && !o; ++i) {
        if (!atomic_exchange(&f->open[i].taken, true)) o = &f->open[i];
    }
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

/* ---- Directories ---- */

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
    if (!dir) err = error_of(errno);
    free(path);
    if (!dir) {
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
        if (!each(to, e->d_name, e->d_type == DT_DIR)) break;
    }
    (void)closedir(dir);
    cart_guard_leave(&f->guard);
    return err;
}

cart_dir_api_t cart_esp32_dirs_interface(cart_esp32_files_t *f)
{
    return (cart_dir_api_t){.ctx = f, .scan = dir_scan};
}
