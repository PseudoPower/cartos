/* What cart_store.h promises, for every port. aside() puts open files away in
 * the middle, or is NULL. The directory is as it was afterwards. */
#ifndef CARTOS_STORE_CHECK_H
#define CARTOS_STORE_CHECK_H

#include "cart_file.h"
#include "cart_store.h"

#include <string.h>

static cart_err_t store_size(const cart_file_api_t *a, const char *name, uint64_t *size, char *buf, size_t n)
{
    void *file = NULL;
    const cart_err_t err = a->open(a->ctx, name, strlen(name), &file, size);
    if (err != CART_OK) return err;
    assert(a->read_at(a->ctx, file, 0u, buf, n) == CART_OK);
    a->close(a->ctx, file);
    return CART_OK;
}

static void store_check(const cart_file_api_t *a, const cart_store_api_t *s, void (*aside)(void))
{
#define PATH(p) p, strlen(p)
    void *f = NULL, *old = NULL;
    uint64_t size = 0u;
    char buf[8] = {0};
    for (uint32_t round = 0u; round < 2u; ++round) { /* the second time over what is there */
        assert(s->create(s->ctx, PATH(".new/one/part.tmp"), &f) == CART_OK);
        assert(s->write_at(s->ctx, f, 0u, "abcdef", 6u) == CART_OK);
        if (aside) aside();
        assert(s->write_at(s->ctx, f, 6u, round ? "gh" : "GH", 2u) == CART_OK);
        assert(s->write_at(s->ctx, f, 0u, "A", 1u) == CART_OK); /* as a header that comes last */
        if (round == 0u) assert(store_size(a, ".new/one/done", &size, buf, 1u) == CART_ERR_NOT_FOUND);
        if (aside) aside();
        assert(s->finish(s->ctx, f, PATH(".new/one/done")) == CART_OK);
        assert(store_size(a, ".new/one/done", &size, buf, 8u) == CART_OK && size == 8u);
        assert(memcmp(buf, round ? "Abcdefgh" : "AbcdefGH", 8u) == 0);
        assert(store_size(a, ".new/one/part.tmp", &size, buf, 1u) == CART_ERR_NOT_FOUND);
    }
    /* Into the directory above, and given up. */
    assert(s->create(s->ctx, PATH(".new/one/part.tmp"), &f) == CART_OK && s->write_at(s->ctx, f, 0u, "x", 1u) == CART_OK);
    assert(s->finish(s->ctx, f, PATH(".new/up")) == CART_OK && store_size(a, ".new/up", &size, buf, 1u) == CART_OK);
    assert(s->create(s->ctx, PATH(".new/one/part.tmp"), &f) == CART_OK && s->write_at(s->ctx, f, 0u, "x", 1u) == CART_OK);
    assert(s->finish(s->ctx, f, NULL, 0u) == CART_OK);
    assert(store_size(a, ".new/one/part.tmp", &size, buf, 1u) == CART_ERR_NOT_FOUND);
    /* Left over by a loss of power: shorter the next time. */
    assert(s->create(s->ctx, PATH(".new/part.tmp"), &old) == CART_OK && s->write_at(s->ctx, old, 0u, "12345", 5u) == CART_OK);
    assert(s->finish(s->ctx, old, PATH(".new/left.tmp")) == CART_OK);
    assert(s->create(s->ctx, PATH(".new/left.tmp"), &f) == CART_OK && s->write_at(s->ctx, f, 0u, "1", 1u) == CART_OK);
    assert(s->finish(s->ctx, f, PATH(".new/left")) == CART_OK);
    assert(store_size(a, ".new/left", &size, buf, 1u) == CART_OK && size == 1u);

    assert(s->create(s->ctx, PATH("../out"), &f) == CART_ERR_DENIED && s->create(s->ctx, PATH("/out"), &f) == CART_ERR_DENIED);
    assert(s->create(s->ctx, PATH(".new/../out"), &f) == CART_ERR_DENIED && s->remove(s->ctx, PATH("../out")) == CART_ERR_DENIED);
    assert(s->create(s->ctx, PATH(".new/left/under"), &f) != CART_OK); /* a file is no directory */
    assert(s->remove(s->ctx, PATH(".new/one")) != CART_OK); /* not empty */
    assert(store_size(a, ".new/one/done", &size, buf, 1u) == CART_OK);
    assert(s->remove(s->ctx, PATH(".new/none")) == CART_ERR_NOT_FOUND);
    static const char *const made[] = {".new/one/done", ".new/one", ".new/up", ".new/left", ".new"};
    for (size_t i = 0u; i < sizeof(made) / sizeof(made[0]); ++i) assert(s->remove(s->ctx, PATH(made[i])) == CART_OK);
#undef PATH
}

#endif
