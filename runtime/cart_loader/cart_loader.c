#include "cart_loader.h"

#include "cart_icon.h"

#include <string.h>

static cart_loader_slot_t *find_slot(cart_loader_t *l, uint32_t load_id)
{
    for (uint32_t i = 0u; i < CART_LOADER_SLOTS; ++i) {
        if (l->slots[i].load_id == load_id) return &l->slots[i];
    }
    return NULL;
}

static void close_file(cart_loader_t *l, cart_loader_slot_t *s)
{
    if (s->file) l->cfg.files.close(l->cfg.files.ctx, s->file);
    s->file = NULL;
}

static cart_err_t read_at(cart_loader_t *l, const cart_loader_slot_t *s, uint32_t offset, void *dst,
                          uint32_t len)
{
    if (s->mapped) {
        memcpy(dst, s->mapped + offset, len);
        return CART_OK;
    }
    return l->cfg.files.read_at(l->cfg.files.ctx, s->file, offset, dst, len);
}

static cart_err_t open_location(cart_loader_t *l, cart_loader_slot_t *s,
                                const cart_location_t *at, uint32_t load_id)
{
    void *file = NULL;
    uint64_t size = at->mapped_bytes;
    if (at->mapped) {
        if ((uintptr_t)at->mapped % 4u != 0u) return CART_ERR_INVALID;
    } else {
        if (!at->uri || !l->cfg.files.open) return CART_ERR_INVALID;
        const cart_file_api_t *f = &l->cfg.files;
        cart_err_t err = f->open(f->ctx, at->uri, strlen(at->uri), &file, &size);
        if (err != CART_OK) return err;
    }
    memset(s, 0, sizeof(*s));
    s->load_id = load_id;
    s->file = file;
    s->mapped = at->mapped;
    s->available = size > UINT32_MAX ? 0u : (uint32_t)size;
    return CART_OK;
}

static cart_err_t begin_inspect(void *ctx, const char *app_id, uint32_t load_id)
{
    cart_loader_t *l = (cart_loader_t *)ctx;
    if (load_id == 0u || find_slot(l, load_id)) return CART_ERR_INVALID;
    cart_loader_slot_t *s = find_slot(l, 0u);
    if (!s) return CART_ERR_BUSY;

    cart_location_t at = {0};
    cart_err_t err = l->cfg.find(l->cfg.find_ctx, app_id, &at);
    if (err != CART_OK) return err;
    return open_location(l, s, &at, load_id);
}

static void take_scenes(const uint8_t *tlv, size_t len, cart_ext_scenes_t *out)
{
    if (out) out->count = (uint8_t)cart_image_scenes(tlv, len, out->scene, CART_APP_SCENES);
}

static cart_err_t inspect(cart_loader_t *l, cart_loader_slot_t *s, cart_manifest_t *out, char *name,
                          cart_ext_scenes_t *scenes)
{
    const uint32_t n = s->available < sizeof(s->head) ? s->available : (uint32_t)sizeof(s->head);
    cart_err_t err = read_at(l, s, 0u, s->head, n);
    if (err == CART_OK) err = cart_image_parse(s->head, n, l->cfg.isa_flags, &s->info);
    if (err != CART_OK) return err;
    const uint32_t size = s->info.file_size;
    if (s->mapped ? size > s->available : size != s->available) return CART_ERR_INVALID;

    const cart_image_part_t *m = &s->info.manifest;
    if (s->mapped) {
        if (cart_crc32(0u, s->mapped + m->offset, m->length) != m->crc) return CART_ERR_INVALID;
        err = cart_image_manifest(s->mapped + m->offset, m->length, &s->info, false, out, name);
        if (err == CART_OK) take_scenes(s->mapped + m->offset, m->length, scenes);
        return err;
    }
    uint8_t *tlv = (uint8_t *)l->cfg.sys.alloc_fn(l->cfg.sys.ctx, m->length);
    if (!tlv) return CART_ERR_NOMEM;
    err = read_at(l, s, m->offset, tlv, m->length);
    if (err == CART_OK && cart_crc32(0u, tlv, m->length) != m->crc) err = CART_ERR_INVALID;
    if (err == CART_OK) err = cart_image_manifest(tlv, m->length, &s->info, true, out, name);
    if (err == CART_OK) take_scenes(tlv, m->length, scenes);
    l->cfg.sys.free_fn(l->cfg.sys.ctx, tlv);
    return err;
}

cart_err_t cart_loader_read_manifest(cart_loader_t *l, const char *uri, cart_manifest_t *out, char *name,
                                     cart_ext_scenes_t *scenes)
{
    cart_loader_slot_t *s = find_slot(l, 0u);
    if (!s) return CART_ERR_BUSY;
    const cart_location_t at = {.uri = uri};
    cart_err_t err = open_location(l, s, &at, 0u);
    if (err != CART_OK) return err;
    err = inspect(l, s, out, name, scenes);
    close_file(l, s);
    return err;
}

/* Each pixel from four. */
static void halve(const uint8_t *in, uint8_t *out)
{
    const uint32_t row = CART_ICON_SIDE / 2u;
    for (uint32_t i = 0u; i < row; ++i) {
        const uint32_t sum = (uint32_t)(in[i] >> 4) + (in[i] & 15u) + (in[row + i] >> 4) + (in[row + i] & 15u);
        const uint32_t grey = (sum + 2u) / 4u;
        if (i % 2u == 0u) out[i / 2u] = (uint8_t)(grey << 4);
        else out[i / 2u] = (uint8_t)(out[i / 2u] | grey);
    }
}

static cart_err_t read_icon(cart_loader_t *l, cart_loader_slot_t *s, uint32_t side, uint8_t *out)
{
    enum { TWO_ROWS = CART_ICON_SIDE, STEP = 4 * TWO_ROWS };
    uint8_t rows[STEP];
    const uint32_t n = s->available < sizeof(s->head) ? s->available : (uint32_t)sizeof(s->head);
    cart_err_t err = read_at(l, s, 0u, s->head, n);
    if (err == CART_OK) err = cart_image_parse(s->head, n, l->cfg.isa_flags, &s->info);
    if (err != CART_OK) return err;
    const cart_image_part_t *p = &s->info.icon;
    if (p->length == 0u) return CART_ERR_NOT_FOUND;
    if (p->length != CART_ICON_BYTES || s->info.file_size != s->available) return CART_ERR_INVALID;
    uint32_t crc = 0u;
    for (uint32_t at = 0u; at < CART_ICON_BYTES; at += STEP) {
        err = read_at(l, s, p->offset + at, rows, STEP);
        if (err != CART_OK) return err;
        crc = cart_crc32(crc, rows, STEP);
        for (uint32_t i = 0u; i < STEP; i += TWO_ROWS) {
            if (side == CART_ICON_SIDE) memcpy(out + at + i, rows + i, TWO_ROWS);
            else halve(rows + i, out + (at + i) / 4u);
        }
    }
    return crc == p->crc ? CART_OK : CART_ERR_INVALID;
}

cart_err_t cart_loader_read_icon(cart_loader_t *l, const char *uri, uint32_t side, uint8_t *out)
{
    if (!out || (side != CART_ICON_SIDE && side != CART_ICON_SIDE / 2u)) return CART_ERR_INVALID;
    cart_loader_slot_t *s = find_slot(l, 0u);
    if (!s) return CART_ERR_BUSY;
    const cart_location_t at = {.uri = uri};
    cart_err_t err = open_location(l, s, &at, 0u);
    if (err != CART_OK) return err;
    err = read_icon(l, s, side, out);
    close_file(l, s);
    return err;
}

static cart_load_status_t poll_inspect(void *ctx, uint32_t load_id, cart_manifest_t *out_manifest,
                                       bool *out_is_xip, cart_err_t *out_err)
{
    cart_loader_t *l = (cart_loader_t *)ctx;
    cart_loader_slot_t *s = load_id ? find_slot(l, load_id) : NULL;
    *out_err = s ? inspect(l, s, out_manifest, NULL, NULL) : CART_ERR_NOT_FOUND;
    if (*out_err != CART_OK) return CART_LOAD_ERROR;
    memcpy(s->app_id, out_manifest->id, sizeof(s->app_id));
    s->inspected = true;
    *out_is_xip = s->mapped != NULL;
    return CART_LOAD_READY;
}

static cart_err_t begin_load_body(void *ctx, uint32_t load_id)
{
    cart_loader_t *l = (cart_loader_t *)ctx;
    cart_loader_slot_t *s = load_id ? find_slot(l, load_id) : NULL;
    if (!s) return CART_ERR_NOT_FOUND;
    if (!s->inspected || s->body) return CART_ERR_INVALID;
    if (!s->mapped) {
        s->copy = (uint8_t *)l->cfg.sys.alloc_fn(l->cfg.sys.ctx, s->info.load_bytes);
        if (!s->copy) return CART_ERR_NOMEM;
    }
    s->body = true;
    return CART_OK;
}

/* Everything up to load_bytes is the head, a section, or padding before one. */
static cart_err_t verify(const cart_loader_slot_t *s, const uint8_t *image)
{
    if (memcmp(image, s->head, s->info.head_bytes) != 0) return CART_ERR_STALE;
    const cart_image_part_t *parts[] = {&s->info.manifest, &s->info.ro, &s->info.data};
    uint32_t end = s->info.head_bytes;
    for (uint32_t i = 0u; i < 3u; ++i) {
        if (parts[i]->length == 0u) continue;
        for (; end < parts[i]->offset; ++end) {
            if (image[end] != 0u) return CART_ERR_INVALID;
        }
        if (s->crc[i] != parts[i]->crc) return CART_ERR_INVALID;
        end = parts[i]->offset + parts[i]->length;
    }
    return CART_OK;
}

static cart_load_status_t poll_load_body(void *ctx, uint32_t load_id, const uint8_t **out_buf,
                                         size_t *out_len, cart_err_t *out_err)
{
    cart_loader_t *l = (cart_loader_t *)ctx;
    cart_loader_slot_t *s = load_id ? find_slot(l, load_id) : NULL;
    if (!s || !s->body) {
        *out_err = CART_ERR_NOT_FOUND;
        return CART_LOAD_ERROR;
    }
    const uint8_t *image = s->mapped ? s->mapped : s->copy;
    const uint32_t left = s->info.load_bytes - s->checked;
    const uint32_t from = s->checked;
    const uint32_t to = from + (left < CART_LOADER_CHUNK ? left : CART_LOADER_CHUNK);
    if (from < to) {
        *out_err = s->mapped ? CART_OK : read_at(l, s, from, s->copy + from, to - from);
        if (*out_err != CART_OK) return CART_LOAD_ERROR;
        const cart_image_part_t *parts[] = {&s->info.manifest, &s->info.ro, &s->info.data};
        for (uint32_t i = 0u; i < 3u; ++i) {
            const uint32_t end = parts[i]->offset + parts[i]->length;
            const uint32_t a = from > parts[i]->offset ? from : parts[i]->offset;
            const uint32_t b = to < end ? to : end;
            if (a < b) s->crc[i] = cart_crc32(s->crc[i], image + a, b - a);
        }
        s->checked = to;
        if (to < s->info.load_bytes) return CART_LOAD_PENDING;
    }
    close_file(l, s);
    *out_err = verify(s, image);
    if (*out_err != CART_OK) return CART_LOAD_ERROR;
    *out_buf = image;
    *out_len = s->info.load_bytes;
    return CART_LOAD_READY;
}

static void release_load(void *ctx, uint32_t load_id, const uint8_t *buf)
{
    (void)buf; /* the slot knows */
    cart_loader_t *l = (cart_loader_t *)ctx;
    cart_loader_slot_t *s = load_id ? find_slot(l, load_id) : NULL;
    if (!s) return;
    close_file(l, s);
    if (s->copy) l->cfg.sys.free_fn(l->cfg.sys.ctx, s->copy);
    memset(s, 0, sizeof(*s));
}

void cart_loader_init(cart_loader_t *l, const cart_loader_cfg_t *cfg)
{
    memset(l, 0, sizeof(*l));
    l->cfg = *cfg;
}

cart_app_loader_t cart_loader_interface(cart_loader_t *l)
{
    return (cart_app_loader_t){
        .ctx = l,
        .begin_inspect = begin_inspect,
        .poll_inspect = poll_inspect,
        .begin_load_body = begin_load_body,
        .poll_load_body = poll_load_body,
        .release_load = release_load
    };
}

uint32_t cart_loader_live(const cart_loader_t *l)
{
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < CART_LOADER_SLOTS; ++i) n += l->slots[i].load_id != 0u;
    return n;
}
