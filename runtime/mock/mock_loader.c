#include "mock_loader.h"
#include <string.h>

static uint64_t loader_now(const mock_loader_t *l)
{
    return l->now_us ? l->now_us(l->clock_ctx) : 0u;
}

static int find_app_idx(const mock_loader_t *l, const char *app_id)
{
    for (uint32_t i = 0; i < l->app_count; ++i) {
        if (strcmp(l->apps[i].reg_id, app_id) == 0) return (int)i;
    }
    return -1;
}

static mock_load_slot_t *find_slot(mock_loader_t *l, uint32_t load_id)
{
    for (uint32_t i = 0; i < MOCK_LOADER_MAX_ACTIVE; ++i) {
        if (l->slots[i].in_use && l->slots[i].load_id == load_id) return &l->slots[i];
    }
    return NULL;
}

static cart_err_t ml_begin_inspect(void *ctx, const char *app_id, uint32_t load_id)
{
    mock_loader_t *l = (mock_loader_t *)ctx;
    ++l->begin_inspect_calls;
    if (!load_id || find_slot(l, load_id)) {
        ++l->id_reuse_errors;
        return CART_ERR_INVALID;
    }

    const int idx = find_app_idx(l, app_id);
    if (idx < 0) return CART_ERR_NOT_FOUND;
    if (l->apps[idx].begin_inspect_err != CART_OK) {
        return l->apps[idx].begin_inspect_err;
    }

    for (uint32_t i = 0; i < MOCK_LOADER_MAX_ACTIVE; ++i) {
        if (!l->slots[i].in_use) {
            l->slots[i] = (mock_load_slot_t){
                .load_id          = load_id,
                .app_idx          = idx,
                .in_use           = true,
                .inspect_start_us = loader_now(l)
            };
            return CART_OK;
        }
    }
    return CART_ERR_NOMEM;
}

static cart_load_status_t ml_poll_inspect(void *ctx,
                                          uint32_t load_id,
                                          cart_manifest_t *out_manifest,
                                          bool *out_is_xip,
                                          cart_err_t *out_err)
{
    mock_loader_t *l = (mock_loader_t *)ctx;
    mock_load_slot_t *s = find_slot(l, load_id);
    if (!s) {
        if (out_err) *out_err = CART_ERR_NOT_FOUND;
        return CART_LOAD_ERROR;
    }
    const mock_app_entry_t *app = &l->apps[s->app_idx];
    if (s->inspect_polls < app->inspect_delay_polls) {
        ++s->inspect_polls;
        return CART_LOAD_PENDING;
    }
    if (app->inspect_delay_us > 0u &&
        loader_now(l) - s->inspect_start_us < app->inspect_delay_us) {
        return CART_LOAD_PENDING;
    }
    if (app->inspect_err != CART_OK) {
        if (out_err) *out_err = app->inspect_err;
        return CART_LOAD_ERROR;
    }
    *out_manifest = app->manifest;
    *out_is_xip = app->is_xip;
    if (out_err) *out_err = CART_OK;
    return CART_LOAD_READY;
}

static cart_err_t ml_begin_load_body(void *ctx, uint32_t load_id)
{
    mock_loader_t *l = (mock_loader_t *)ctx;
    ++l->begin_body_calls;
    mock_load_slot_t *s = find_slot(l, load_id);
    if (!s) return CART_ERR_NOT_FOUND;
    const mock_app_entry_t *app = &l->apps[s->app_idx];
    if (app->begin_body_err != CART_OK) return app->begin_body_err;
    s->body_started = true;
    s->body_polls = 0u;
    s->body_start_us = loader_now(l);
    return CART_OK;
}

static cart_load_status_t ml_poll_load_body(void *ctx,
                                            uint32_t load_id,
                                            const uint8_t **out_buf,
                                            size_t *out_len,
                                            cart_err_t *out_err)
{
    mock_loader_t *l = (mock_loader_t *)ctx;
    mock_load_slot_t *s = find_slot(l, load_id);
    if (!s || !s->body_started) {
        if (out_err) *out_err = CART_ERR_INVALID;
        return CART_LOAD_ERROR;
    }
    const mock_app_entry_t *app = &l->apps[s->app_idx];
    if (s->body_polls < app->body_delay_polls) {
        ++s->body_polls;
        return CART_LOAD_PENDING;
    }
    if (app->body_delay_us > 0u &&
        loader_now(l) - s->body_start_us < app->body_delay_us) {
        return CART_LOAD_PENDING;
    }
    if (app->body_err != CART_OK) {
        if (out_err) *out_err = app->body_err;
        return CART_LOAD_ERROR;
    }
    s->body_delivered = true;
    s->delivered_buf = app->image;
    *out_buf = app->image;
    *out_len = app->image_len;
    if (out_err) *out_err = CART_OK;
    return CART_LOAD_READY;
}

static void ml_release_load(void *ctx, uint32_t load_id, const uint8_t *buf)
{
    mock_loader_t *l = (mock_loader_t *)ctx;
    mock_load_slot_t *s = find_slot(l, load_id);
    if (!s) {
        ++l->double_release_errors;
        return;
    }
    if (s->body_delivered) {
        if (buf != s->delivered_buf) ++l->bad_buf_errors;
    } else {
        if (buf != NULL) ++l->bad_buf_errors;
    }

    if (l->release_count < MOCK_LOADER_MAX_LOG) {
        mock_release_rec_t *rec = &l->releases[l->release_count++];
        *rec = (mock_release_rec_t){
            .load_id          = load_id,
            .buf              = buf,
            .body_was_started = s->body_started
        };
        memcpy(rec->app_id, l->apps[s->app_idx].reg_id, sizeof(rec->app_id));
    }
    *s = (mock_load_slot_t){0};
}

void mock_loader_init(mock_loader_t *l, uint64_t (*now_us)(void *), void *clock_ctx)
{
    memset(l, 0, sizeof(*l));
    l->now_us = now_us;
    l->clock_ctx = clock_ctx;
}

mock_app_entry_t *mock_loader_add_app(mock_loader_t *l,
                                      const char *reg_id,
                                      const uint8_t *image,
                                      size_t image_len,
                                      bool is_xip)
{
    if (l->app_count >= MOCK_LOADER_MAX_APPS) return NULL;
    mock_app_entry_t *e = &l->apps[l->app_count++];
    memset(e, 0, sizeof(*e));
    const size_t len = strlen(reg_id);
    const size_t n = (len < CART_APP_ID_MAX - 1u) ? len : (CART_APP_ID_MAX - 1u);
    memcpy(e->reg_id, reg_id, n);
    memcpy(e->manifest.id, reg_id, n);
    e->manifest.abi_ver = 1u;
    e->manifest.ram_bytes = 65536u;
    e->is_xip = is_xip;
    if (is_xip) {
        e->manifest.arch = CART_ARCH_NATIVE;
        e->manifest.image_bytes = 0u;
    } else {
        /* Copied images are RV32IM; Native occupancy is always 0. */
        e->manifest.arch = CART_ARCH_RV32IM;
        e->manifest.image_bytes = (uint32_t)image_len;
    }
    e->image = image;
    e->image_len = image_len;
    return e;
}

mock_app_entry_t *mock_loader_find_app(mock_loader_t *l, const char *reg_id)
{
    const int idx = find_app_idx(l, reg_id);
    return (idx >= 0) ? &l->apps[idx] : NULL;
}

uint32_t mock_loader_live_count(const mock_loader_t *l)
{
    uint32_t n = 0u;
    for (uint32_t i = 0; i < MOCK_LOADER_MAX_ACTIVE; ++i) {
        if (l->slots[i].in_use) ++n;
    }
    return n;
}

cart_app_loader_t mock_loader_interface(mock_loader_t *l)
{
    return (cart_app_loader_t){
        .ctx            = l,
        .begin_inspect  = ml_begin_inspect,
        .poll_inspect   = ml_poll_inspect,
        .begin_load_body = ml_begin_load_body,
        .poll_load_body = ml_poll_load_body,
        .release_load   = ml_release_load
    };
}
