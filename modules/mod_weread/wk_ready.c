#include "wk_priv.h"

#include "cart_abi_wire.h"
#include "ikb/ikb_chapter.h"
#include "ikb/ikb_codec.h"

#include <string.h>

/* "CWR1" count:u32 contents:u32 crc:u32, then uid:u32 size:u32 of each chapter that
 * is there, in the order of the book. It can be lost: then every file is looked at
 * once more. */
#define MAGIC 0x31525743u
#define HEAD  16u
#define EACH  8u

static size_t path_of(const wk_book_t *b, const char *name, char out[CART_BOOK_PATH])
{
    const size_t n = strlen(b->dir), len = strlen(name);
    if (n + len >= CART_BOOK_PATH) return 0u;
    memcpy(out, b->dir, n);
    memcpy(out + n, name, len + 1u);
    return n + len;
}

static void take(wk_book_t *b, cart_rd_t *r, uint32_t count)
{
    uint32_t at = 0u;
    for (uint32_t i = 0u; i < count; ++i) {
        const uint32_t uid = cart_rd_u32(r), size = cart_rd_u32(r);
        uint32_t k = 0u;
        while (k < b->count && b->ch[at].uid != uid) {
            ++k;
            at = at + 1u < b->count ? at + 1u : 0u;
        }
        if (k < b->count && size != UINT32_MAX) atomic_store(&b->ch[at].size, size + 1u);
    }
}

void wk_ready_load(wk_book_t *b, const cart_sys_hal_t *sys, const mod_weread_cfg_t *cfg)
{
    char path[CART_BOOK_PATH];
    const cart_file_api_t *f = &cfg->files;
    const size_t n = path_of(b, "ready.lst", path);
    void *file = NULL;
    uint64_t size = 0u;
    if (n == 0u || b->count == 0u || f->open(f->ctx, path, n, &file, &size) != CART_OK) return;
    uint8_t *all = size >= HEAD && size <= HEAD + (uint64_t)WK_CHAPTERS * EACH ? (uint8_t *)sys->alloc_fn(sys->ctx, (size_t)size) : NULL;
    if (all && f->read_at(f->ctx, file, 0u, all, (size_t)size) == CART_OK) {
        cart_rd_t r = cart_rd_init(all, (size_t)size);
        const uint32_t magic = cart_rd_u32(&r), count = cart_rd_u32(&r), contents = cart_rd_u32(&r), crc = cart_rd_u32(&r);
        if (magic == MAGIC && (size - HEAD) / EACH == count && (size - HEAD) % EACH == 0u && ikb_crc32(all + HEAD, (size_t)size - HEAD) == crc) {
            b->contents = contents;
            take(b, &r, count);
        }
    }
    if (all) sys->free_fn(sys->ctx, all);
    f->close(f->ctx, file);
}

void wk_ready_save(wk_book_t *b, const cart_sys_hal_t *sys, const mod_weread_cfg_t *cfg)
{
    char path[CART_BOOK_PATH];
    const cart_store_api_t *s = &cfg->store;
    const size_t most = HEAD + (size_t)b->count * EACH;
    b->unsaved = false; /* once: the next change tries again */
    size_t n = path_of(b, "ready.new", path);
    uint8_t *all = n != 0u ? (uint8_t *)sys->alloc_fn(sys->ctx, most) : NULL;
    if (!all) return;
    cart_wr_t w = cart_wr_init(all, most);
    cart_wr_zero(&w, HEAD);
    for (uint32_t i = 0u; i < b->count; ++i) {
        const uint32_t size = atomic_load(&b->ch[i].size);
        if (size == 0u) continue;
        cart_wr_u32(&w, b->ch[i].uid);
        cart_wr_u32(&w, size - 1u);
    }
    cart_wr_t h = cart_wr_init(all, HEAD);
    cart_wr_u32(&h, MAGIC);
    cart_wr_u32(&h, (uint32_t)((w.len - HEAD) / EACH));
    cart_wr_u32(&h, b->contents);
    cart_wr_u32(&h, ikb_crc32(all + HEAD, w.len - HEAD));
    void *file = NULL;
    if (s->create(s->ctx, path, n, &file) == CART_OK) {
        const bool good = s->write_at(s->ctx, file, 0u, all, w.len) == CART_OK;
        n = path_of(b, "ready.lst", path);
        (void)s->finish(s->ctx, file, good ? path : NULL, good ? n : 0u);
    }
    sys->free_fn(sys->ctx, all);
}

/* ---- One file ---- */

typedef struct { const cart_file_api_t *f; void *file; uint64_t size; } source_t;

static ikb_err_t read_at(void *ctx, uint64_t at, void *dst, size_t n)
{
    const source_t *s = (const source_t *)ctx;
    if (at > s->size || n > s->size - at) return IKB_ERR_FORMAT;
    return s->f->read_at(s->f->ctx, s->file, at, dst, n) == CART_OK ? IKB_OK : IKB_ERR_IO;
}

static ikb_err_t get_size(void *ctx, uint64_t *out)
{
    *out = ((const source_t *)ctx)->size;
    return IKB_OK;
}

bool wk_ready_check(const mod_weread_cfg_t *cfg, const char *path, size_t len, uint32_t uid, uint64_t *size)
{
    source_t s = {.f = &cfg->files};
    if (s.f->open(s.f->ctx, path, len, &s.file, &s.size) != CART_OK) return false;
    const ikb_io_t io = {.read_at = read_at, .get_size = get_size, .ctx = &s};
    ikc_reader_t r;
    const bool good = s.size <= UINT32_MAX && ikc_open(&r, &io, NULL) == IKB_OK && r.hdr.chapter_uid == uid;
    s.f->close(s.f->ctx, s.file);
    *size = s.size;
    return good;
}
