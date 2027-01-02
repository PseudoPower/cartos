#include "rdr_priv.h"

#include <string.h>

/* Everything there is to know about how a place is kept is in this file:
 *
 *   .cartos/places/<key>   magic, chapter, offset, each u32, and their hash */
#define DIR   ".cartos/places/"
#define MAGIC 0x314C5043u /* "CPL1" */
#define SIZE  20u
#define PATH  (sizeof(DIR) + RDR_KEY)

static const char tmp[] = DIR "place.tmp";

static size_t path_of(const char *key, char path[PATH])
{
    memcpy(path, DIR, sizeof(DIR) - 1u);
    memcpy(path + sizeof(DIR) - 1u, key, RDR_KEY);
    return strlen(path);
}

static void encode(uint8_t buf[SIZE], cart_reader_loc_t at)
{
    cart_wr_t w = cart_wr_init(buf, SIZE);
    cart_wr_u32(&w, MAGIC);
    cart_reader_loc_encode(&w, at);
    const uint64_t h = rdr_hash(0u, buf, w.len);
    cart_wr_u32(&w, (uint32_t)h);
    cart_wr_u32(&w, (uint32_t)(h >> 32));
}

bool rdr_place_load(const cart_file_api_t *files, const char *key, cart_reader_loc_t *out)
{
    char path[PATH];
    uint8_t is[SIZE], should[SIZE];
    void *file = NULL;
    uint64_t size = 0u;
    if (files->open(files->ctx, path, path_of(key, path), &file, &size) != CART_OK) return false;
    const bool read = size == SIZE && files->read_at(files->ctx, file, 0u, is, SIZE) == CART_OK;
    files->close(files->ctx, file);
    if (!read) return false;
    cart_rd_t r = cart_rd_init(is + 4, SIZE - 4u);
    const cart_reader_loc_t at = cart_reader_loc_decode(&r);
    encode(should, at);
    if (memcmp(is, should, SIZE) != 0) return false;
    *out = at;
    return true;
}

cart_err_t rdr_place_save(const cart_store_api_t *store, const char *key, cart_reader_loc_t at)
{
    char path[PATH];
    uint8_t buf[SIZE];
    void *file = NULL;
    encode(buf, at);
    cart_err_t err = store->create(store->ctx, tmp, sizeof(tmp) - 1u, &file);
    if (err != CART_OK) return err;
    err = store->write_at(store->ctx, file, 0u, buf, SIZE);
    const size_t len = path_of(key, path);
    const cart_err_t end = store->finish(store->ctx, file, err == CART_OK ? path : NULL, err == CART_OK ? len : 0u);
    return err != CART_OK ? err : end;
}
