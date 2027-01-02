/* Files of the ESP32 port: the fence, and files put aside while the card sleeps. */
#include "cart_esp32_files.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#undef NDEBUG
#include <assert.h>
#include "store_check.h"

static char root[64], path[128];
static cart_esp32_files_t files;
static bool refuse;
static int depth, entered;

static bool enter(void *ctx) { (void)ctx; if (refuse) return false; ++depth; ++entered; return true; }
static void leave(void *ctx) { (void)ctx; --depth; assert(depth == 0); }

static void put(const char *name, const char *text)
{
    (void)snprintf(path, sizeof(path), "%s/%s", root, name);
    FILE *f = fopen(path, "wb");
    assert(f && fputs(text, f) >= 0 && fclose(f) == 0);
}

static void *opened(const cart_file_api_t *a, const char *name, uint64_t size)
{
    void *file = NULL;
    uint64_t got = 0u;
    assert(a->open(a->ctx, name, strlen(name), &file, &got) == CART_OK && file && got == size);
    return file;
}

static cart_err_t open_err(const cart_file_api_t *a, const char *name)
{
    void *file = NULL;
    uint64_t size;
    const cart_err_t err = a->open(a->ctx, name, strlen(name), &file, &size);
    assert(err != CART_OK);
    return err;
}

static bool count(void *to, const char *name, bool is_dir)
{
    (void)name;
    *(int *)to += is_dir ? 100 : 1;
    return true;
}

static void aside(void) { cart_esp32_files_suspend(&files); }

int main(void)
{
    strcpy(root, "/tmp/cartos-files.XXXXXX");
    assert(mkdtemp(root));
    put("a", "0123456789");
    put("b", "abc");
    (void)snprintf(path, sizeof(path), "%s/dir", root);
    assert(mkdir(path, 0700) == 0);
    const cart_file_api_t a = cart_esp32_files_interface(&files);
    const cart_dir_api_t dirs = cart_esp32_dirs_interface(&files);
    assert(open_err(&a, "a") == CART_ERR_IO); /* no card */
    files.root = root;
    files.guard = (cart_guard_t){enter, leave, NULL};
    static const char *const bad[] = {"/a", "../a", "dir/../a", "a/", "./a", "a\\b", "c:a", "a\n"};
    for (size_t i = 0u; i < sizeof(bad) / sizeof(*bad); ++i) assert(open_err(&a, bad[i]) == CART_ERR_DENIED);
    assert(open_err(&a, "") == CART_ERR_INVALID && open_err(&a, "none") == CART_ERR_NOT_FOUND);
    assert(open_err(&a, "dir") == CART_ERR_IO);
    int n = 0;
    assert(dirs.scan(dirs.ctx, "", 0u, count, &n) == CART_OK && n == 102);

    char buf[8] = {0};
    void *f = opened(&a, "a", 10u), *g = opened(&a, "b", 3u);
    assert(a.read_at(a.ctx, f, 2u, buf, 3u) == CART_OK && memcmp(buf, "234", 3u) == 0);
    assert(a.read_at(a.ctx, f, 8u, buf, 3u) == CART_ERR_IO); /* past the end */

    /* Put aside, and back with the next read. */
    cart_esp32_files_suspend(&files);
    cart_esp32_files_suspend(&files);
    for (uint32_t i = 0u; i < CART_ESP32_FILES_OPEN; ++i) assert(!files.open[i].path || files.open[i].fd < 0);
    assert(a.read_at(a.ctx, f, 4u, buf, 2u) == CART_OK && memcmp(buf, "45", 2u) == 0);

    /* Changed, gone, no card, refused: an error each time, and no crash on close. */
    cart_esp32_files_suspend(&files);
    put("a", "01234567890");
    assert(a.read_at(a.ctx, f, 0u, buf, 1u) == CART_ERR_IO);
    (void)snprintf(path, sizeof(path), "%s/b", root);
    assert(unlink(path) == 0);
    assert(a.read_at(a.ctx, g, 0u, buf, 1u) == CART_ERR_IO);
    files.root = NULL;
    assert(a.read_at(a.ctx, f, 0u, buf, 1u) == CART_ERR_IO);
    files.root = root;
    refuse = true;
    assert(a.read_at(a.ctx, f, 0u, buf, 1u) == CART_ERR_IO && open_err(&a, "a") == CART_ERR_IO);
    assert(dirs.scan(dirs.ctx, "", 0u, count, &n) == CART_ERR_IO);
    refuse = false;
    a.close(a.ctx, f);
    a.close(a.ctx, g);

    /* As many as there are places, each given back. */
    void *all[CART_ESP32_FILES_OPEN];
    for (uint32_t i = 0u; i < CART_ESP32_FILES_OPEN; ++i) all[i] = opened(&a, "a", 11u);
    assert(open_err(&a, "a") == CART_ERR_BUSY);
    for (uint32_t i = 0u; i < CART_ESP32_FILES_OPEN; ++i) a.close(a.ctx, all[i]);
    f = opened(&a, "a", 11u);
    a.close(a.ctx, f);
    assert(depth == 0 && entered > 10);

    const cart_store_api_t store = cart_esp32_store_interface(&files);
    store_check(&a, &store, aside);
    /* The card is taken away in the middle. */
    assert(store.create(store.ctx, "new", 3u, &f) == CART_OK && store.write_at(store.ctx, f, 0u, "1", 1u) == CART_OK);
    files.root = NULL;
    assert(store.write_at(store.ctx, f, 1u, "2", 1u) == CART_ERR_IO && store.finish(store.ctx, f, "x", 1u) == CART_ERR_IO);
    assert(store.create(store.ctx, "new", 3u, &f) == CART_ERR_IO);
    files.root = root;
    assert(store.remove(store.ctx, "new", 3u) == CART_OK && depth == 0);
    for (uint32_t i = 0u; i < CART_ESP32_FILES_OPEN; ++i) assert(!atomic_load(&files.open[i].taken));

    (void)snprintf(path, sizeof(path), "%s/a", root);
    assert(unlink(path) == 0);
    (void)snprintf(path, sizeof(path), "%s/dir", root);
    assert(rmdir(path) == 0 && rmdir(root) == 0);
    return 0;
}
