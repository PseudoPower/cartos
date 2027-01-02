/* POSIX port: worker start, wake and join, and the fenced file tree. */
#include "nap.h"
#include "cart_posix.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#undef NDEBUG
#include <assert.h>
#include "store_check.h"

typedef struct {
    atomic_uint calls;
    atomic_uint left;   /* answers NOW this many times */
    uint32_t    then;
} job_t;

static uint32_t work(void *ctx)
{
    job_t *j = (job_t *)ctx;
    atomic_fetch_add(&j->calls, 1u);
    if (atomic_load(&j->left) == 0u) return j->then;
    atomic_fetch_sub(&j->left, 1u);
    return CART_WORK_NOW;
}

static void wait_for(const job_t *j, uint32_t calls)
{
    for (uint32_t i = 0u; i < 5000u && atomic_load(&j->calls) < calls; ++i) nap_us(1000);
    assert(atomic_load(&j->calls) >= calls);
}

static void test_worker(void)
{
    cart_worker_t w;
    job_t j = {.then = CART_WORK_IDLE};
    atomic_init(&j.calls, 0u);
    atomic_init(&j.left, 3u);
    assert(cart_worker_init(&w) == CART_OK);
    cart_worker_notify(&w); /* before start */
    assert(cart_worker_start(&w, work, &j) == CART_OK);
    assert(cart_worker_start(&w, work, &j) == CART_ERR_BUSY);
    wait_for(&j, 4u);
    cart_worker_notify(&w); /* out of an endless wait */
    wait_for(&j, 5u);
    cart_worker_stop(&w);
    const uint32_t calls = atomic_load(&j.calls);
    cart_worker_notify(&w);
    nap_us(20000);
    assert(atomic_load(&j.calls) == calls); /* gone for good */

    j.then = 1000u; /* timed: runs again on its own */
    assert(cart_worker_start(&w, work, &j) == CART_OK);
    wait_for(&j, calls + 5u);
    cart_worker_deinit(&w);

    for (uint32_t i = 0u; i < 200u; ++i) { /* notify racing with stop */
        assert(cart_worker_init(&w) == CART_OK);
        j.then = CART_WORK_IDLE;
        assert(cart_worker_start(&w, work, &j) == CART_OK);
        cart_worker_notify(&w);
        cart_worker_deinit(&w);
    }
}

static void put(const char *dir, const char *name, const char *text)
{
    char path[256];
    assert(snprintf(path, sizeof(path), "%s/%s", dir, name) < (int)sizeof(path));
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(text, 1u, strlen(text), f) == strlen(text) && fclose(f) == 0);
}

static cart_err_t try_open(const cart_file_api_t *api, const char *uri)
{
    void *file = NULL;
    uint64_t size = 0u;
    const cart_err_t err = api->open(api->ctx, uri, strlen(uri), &file, &size);
    if (err == CART_OK) api->close(api->ctx, file);
    return err;
}

static uint32_t found, limit;

static bool each(void *to, const char *name, bool is_dir)
{
    char *all = (char *)to;
    (void)snprintf(all + strlen(all), 64u - strlen(all), "%s%s ", name, is_dir ? "/" : "");
    return ++found != limit;
}

static cart_err_t scan(const cart_dir_api_t *dirs, const char *uri, char *all)
{
    all[0] = '\0';
    found = 0u;
    return dirs->scan(dirs->ctx, uri, strlen(uri), each, all);
}

static void test_dirs(cart_posix_files_t *f)
{
    const cart_dir_api_t dirs = cart_posix_dirs_interface(f);
    char all[64];
    limit = 0u;
    for (uint32_t i = 0u; i < 2u; ++i) { /* from the start each time, without the links */
        assert(scan(&dirs, "", all) == CART_OK && found == 2u && strstr(all, "sub/ ") && strstr(all, "书.txt "));
    }
    assert(scan(&dirs, "sub", all) == CART_OK && strcmp(all, "a ") == 0);
    limit = 1u;
    assert(scan(&dirs, "", all) == CART_OK && found == 1u);
    static const char *const bad[] = {"missing", "书.txt", "..", "linkdir", "/", "sub/.."};
    static const cart_err_t why[] = {CART_ERR_NOT_FOUND, CART_ERR_NOT_FOUND, CART_ERR_DENIED,
                                     CART_ERR_DENIED, CART_ERR_DENIED, CART_ERR_DENIED};
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); ++i) assert(scan(&dirs, bad[i], all) == why[i] && found == 0u);
}

static void test_store(cart_posix_files_t *f)
{
    const cart_file_api_t api = cart_posix_files_interface(f);
    const cart_store_api_t store = cart_posix_store_interface(f);
    void *file = NULL;
    store_check(&api, &store, NULL);
    assert(store.create(store.ctx, "linkdir/new", 11u, &file) != CART_OK);
}

static void test_files(void)
{
    char base[] = "/tmp/cartos-posix-XXXXXX", root[64], path[128], target[128];
    assert(mkdtemp(base));
    (void)snprintf(root, sizeof(root), "%s/lib", base);
    assert(mkdir(root, 0700) == 0);
    (void)snprintf(path, sizeof(path), "%s/sub", root);
    assert(mkdir(path, 0700) == 0);
    put(base, "secret", "no");
    put(root, "书.txt", "0123456789");
    put(root, "sub/a", "x");
    (void)snprintf(path, sizeof(path), "%s/link", root);
    (void)snprintf(target, sizeof(target), "%s/secret", base);
    assert(symlink(target, path) == 0);
    (void)snprintf(path, sizeof(path), "%s/linkdir", root);
    assert(symlink(base, path) == 0);

    cart_posix_files_t f;
    assert(cart_posix_files_init(&f, "/nonexistent/x") == CART_ERR_NOT_FOUND);
    assert(cart_posix_files_init(&f, root) == CART_OK);
    const cart_file_api_t api = cart_posix_files_interface(&f);

    void *file;
    uint64_t size;
    char buf[5] = {0};
    assert(api.open(api.ctx, "书.txt---", 7u, &file, &size) == CART_OK && size == 10u); /* not terminated */
    assert(api.read_at(api.ctx, file, 6u, buf, 4u) == CART_OK && memcmp(buf, "6789", 4u) == 0);
    assert(api.read_at(api.ctx, file, 7u, buf, 4u) == CART_ERR_IO); /* past the end */
    api.close(api.ctx, file);

    assert(try_open(&api, "sub/a") == CART_OK);
    assert(try_open(&api, "missing") == CART_ERR_NOT_FOUND);
    assert(try_open(&api, "sub") == CART_ERR_IO);
    static const char *const out[] = {"/etc/passwd", "../secret", "sub/../../secret", "./sub/a", "sub//a",
                                      "..", "link", "linkdir/secret"};
    for (size_t i = 0u; i < sizeof(out) / sizeof(out[0]); ++i) {
        assert(try_open(&api, out[i]) == CART_ERR_DENIED);
    }
    assert(try_open(&api, "") == CART_ERR_INVALID);
    assert(api.open(api.ctx, "sub\0/a", 6u, &file, &size) == CART_ERR_INVALID);
    test_dirs(&f);
    test_store(&f);
    put(root, "z.cart", "test");
    put(root, "A.cart", "test");
    put(root, ".hidden.cart", "test");
    assert(symlinkat("A.cart", f.root, "link.cart") == 0);
    assert(mkdirat(f.root, "dir.cart", 0700) == 0);
    static char names[2][CART_POSIX_NAME_MAX];
    size_t count;
    assert(cart_posix_scan_carts(&f, names, 1u, &count) == CART_ERR_OVERFLOW && count == 0u);
    assert(cart_posix_scan_carts(&f, names, 2u, &count) == CART_OK && count == 2u);
    assert(strcmp(names[0], "A.cart") == 0 && strcmp(names[1], "z.cart") == 0);
    cart_posix_files_deinit(&f);

    static const char *const made[] = {"lib/z.cart", "lib/A.cart", "lib/.hidden.cart",
                                       "lib/link.cart", "lib/dir.cart", "lib/link", "lib/linkdir", "lib/sub/a", "lib/书.txt", "lib/sub", "lib", "secret"};
    for (size_t i = 0u; i < sizeof(made) / sizeof(made[0]); ++i) {
        (void)snprintf(path, sizeof(path), "%s/%s", base, made[i]);
        assert(remove(path) == 0);
    }
    assert(rmdir(base) == 0);
}

int main(void)
{
    test_worker();
    test_files();
    return 0;
}
