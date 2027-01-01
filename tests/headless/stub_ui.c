#include "ui_surface.h"
#include "stub_ui.h"

static uint32_t find(const stub_ui_tree_t *t, uint32_t id)
{
    uint32_t i = 0u;
    while (i < t->count && t->node[i].id != id) ++i;
    return i;
}

static void take_out(stub_ui_tree_t *t, uint32_t i)
{
    --t->count;
    memmove(&t->node[i], &t->node[i + 1u], (t->count - i) * sizeof(t->node[0]));
}

static bool is_inside(const stub_ui_tree_t *t, uint32_t id, uint32_t ancestor)
{
    while (id != 0u && id != ancestor) {
        const uint32_t i = find(t, id);
        id = i < t->count ? t->node[i].parent : 0u;
    }
    return id == ancestor;
}

static cart_err_t check_parent(const stub_ui_tree_t *t, uint32_t parent)
{
    const uint32_t i = find(t, parent);
    if (i == t->count) return CART_ERR_NOT_FOUND;
    return cart_ui_is_container(t->node[i].kind) ? CART_OK : CART_ERR_INVALID;
}

static cart_err_t create(stub_ui_tree_t *t, const cart_ui_cmd_t *c)
{
    if (find(t, c->node_id) < t->count) return CART_ERR_INVALID;
    if (c->kind == CART_UI_SCREEN) {
        for (uint32_t i = 0u; i < t->count; ++i) {
            if (t->node[i].kind == CART_UI_SCREEN) return CART_ERR_INVALID;
        }
    } else {
        const cart_err_t err = check_parent(t, c->parent_id);
        if (err != CART_OK) return err;
    }
    if (t->count == STUB_UI_NODES) return CART_ERR_NOMEM;
    stub_ui_node_t *n = &t->node[t->count++];
    memset(n, 0, sizeof(*n));
    n->id = c->node_id;
    n->parent = c->parent_id;
    n->kind = c->kind;
    n->value[CART_UI_PROP_VISIBLE] = 1u;
    n->value[CART_UI_PROP_ENABLED] = 1u;
    return CART_OK;
}

static cart_err_t set_prop(cart_host_t *host, stub_ui_tree_t *t, const cart_ui_cmd_t *c)
{
    const uint32_t i = find(t, c->node_id);
    if (i == t->count) return CART_ERR_NOT_FOUND;
    stub_ui_node_t *n = &t->node[i];
    if (!cart_ui_prop_allowed(n->kind, c->prop)) return CART_ERR_INVALID;
    if (cart_ui_prop_is_text(c->prop)) {
        if (c->prop != CART_UI_PROP_TEXT) return CART_OK;
        const size_t len = c->text_len < STUB_UI_TEXT ? c->text_len : STUB_UI_TEXT - 1u;
        memcpy(n->text, c->text, len);
        n->text[len] = '\0';
        return CART_OK;
    }
    uint32_t parent_kind = 0u;
    if (n->parent != 0u) {
        const uint32_t p = find(t, n->parent);
        if (p < t->count) parent_kind = t->node[p].kind;
    }
    if (!cart_ui_node_value_ok(n->kind, parent_kind, c->prop, c->value)) return CART_ERR_INVALID;
    if (c->prop == CART_UI_PROP_BLOB && c->value != CART_HANDLE_INVALID) {
        if (!cart_handle_get(host, c->value, CART_TYPE_BLOB)) return CART_ERR_NOT_FOUND;
        n->surface = NULL;
        n->value[CART_UI_PROP_SURFACE] = CART_HANDLE_INVALID;
    }
    if (c->prop == CART_UI_PROP_SURFACE) {
        const cart_surface_desc_t *s = NULL;
        if (c->value != CART_HANDLE_INVALID) {
            s = (const cart_surface_desc_t *)cart_handle_get(host, c->value, CART_TYPE_SURFACE);
            if (!s) return CART_ERR_NOT_FOUND;
            if (!cart_surface_valid(s)) return CART_ERR_INVALID;
            n->value[CART_UI_PROP_BLOB] = CART_HANDLE_INVALID;
        }
        n->surface = s;
    }
    n->value[c->prop] = c->value;
    return CART_OK;
}

static cart_err_t remove_subtree(stub_ui_tree_t *t, uint32_t id)
{
    uint32_t i = find(t, id);
    if (i == t->count) return CART_ERR_NOT_FOUND;
    take_out(t, i);
    i = 0u;
    while (i < t->count) { /* orphans, then theirs */
        if (t->node[i].parent != 0u && find(t, t->node[i].parent) == t->count) {
            take_out(t, i);
            i = 0u;
        } else {
            ++i;
        }
    }
    return CART_OK;
}

static cart_err_t move(stub_ui_tree_t *t, const cart_ui_cmd_t *c)
{
    static stub_ui_node_t moved;
    const uint32_t from = find(t, c->node_id);
    if (from == t->count) return CART_ERR_NOT_FOUND;
    const cart_err_t err = check_parent(t, c->parent_id);
    if (err != CART_OK) return err;
    if (t->node[from].kind == CART_UI_SCREEN || is_inside(t, c->parent_id, c->node_id)) {
        return CART_ERR_INVALID;
    }
    moved = t->node[from];
    moved.parent = c->parent_id;
    take_out(t, from);

    uint32_t to = 0u;
    for (uint32_t nth = 0u; to < t->count; ++to) {
        if (t->node[to].parent == c->parent_id && nth++ == c->index) break;
    }
    memmove(&t->node[to + 1u], &t->node[to], (t->count - to) * sizeof(t->node[0]));
    t->node[to] = moved;
    ++t->count;
    return CART_OK;
}

static void drop_surfaces(const stub_ui_tree_t *t)
{
    for (uint32_t i = 0u; i < t->count; ++i) {
        const cart_surface_desc_t *s = t->node[i].surface;
        if (s && s->release) s->release(s);
    }
}

static cart_err_t apply(stub_ui_t *ui, cart_host_t *host, const uint8_t *req, size_t req_len)
{
    cart_err_t err = cart_ui_batch_check(req, req_len);
    if (err != CART_OK) return err;
    ui->next = ui->tree; /* work on a copy, so an error leaves nothing behind */
    cart_rd_t r = cart_rd_init(req, req_len);
    cart_ui_cmd_t c;
    while (r.pos < r.len && cart_ui_cmd_next(&r, &c)) {
        switch (c.op) {
        case CART_UI_CREATE:   err = create(&ui->next, &c); break;
        case CART_UI_SET_PROP: err = set_prop(host, &ui->next, &c); break;
        case CART_UI_REMOVE:   err = remove_subtree(&ui->next, c.node_id); break;
        case CART_UI_MOVE:     err = move(&ui->next, &c); break;
        case CART_UI_COMMIT:   break;
        }
        if (err != CART_OK) return err;
    }
    for (uint32_t i = 0u; i < ui->next.count; ++i) {
        const cart_surface_desc_t *s = ui->next.node[i].surface;
        if (s && s->retain) s->retain(s);
    }
    drop_surfaces(&ui->tree);
    ui->tree = ui->next;
    ui->hint = (cart_refresh_hint_t)c.value; /* the last record is COMMIT */
    ++ui->commits;
    cart_host_mark_ui_dirty(host);
    return CART_OK;
}

static cart_err_t node_size(const stub_ui_t *ui, uint32_t node_id,
                            uint16_t *out_w, uint16_t *out_h)
{
    const uint32_t i = find(&ui->tree, node_id);
    if (i == ui->tree.count) return CART_ERR_NOT_FOUND;
    const stub_ui_node_t *n = &ui->tree.node[i];
    *out_w = ui->metrics.width;
    if (n->kind == CART_UI_TOP_BAR) {
        *out_h = STUB_UI_TOP_BAR_HEIGHT < ui->metrics.height
                     ? (uint16_t)STUB_UI_TOP_BAR_HEIGHT : ui->metrics.height;
        return CART_OK;
    }
    *out_h = ui->metrics.height;
    if (n->kind != CART_UI_SCREEN) {
        for (uint32_t j = 0u; j < ui->tree.count; ++j) {
            if (ui->tree.node[j].kind == CART_UI_TOP_BAR &&
                ui->tree.node[j].value[CART_UI_PROP_VISIBLE] != 0u &&
                ui->metrics.height > STUB_UI_TOP_BAR_HEIGHT) {
                *out_h = (uint16_t)(ui->metrics.height - STUB_UI_TOP_BAR_HEIGHT);
                break;
            }
        }
    }
    return CART_OK;
}

static cart_err_t ui_call(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                          const uint8_t *req, size_t req_len, uint8_t *resp, size_t *resp_io_len)
{
    stub_ui_t *ui = (stub_ui_t *)ctx;
    ui->svc_id = account.svc_id;
    if (op == CART_UI_OP_SURFACE) {
        return ui_upload_surface(&ui->sys, host, account, req, req_len, resp, resp_io_len);
    }
    if (op == CART_UI_OP_APPLY_BATCH) {
        if (resp_io_len) *resp_io_len = 0u;
        return apply(ui, host, req, req_len);
    }
    if (op == CART_UI_OP_GET_SIZE) {
        uint32_t node_id = 0u;
        if (!resp || !resp_io_len || !cart_ui_size_req_decode(req, req_len, &node_id)) {
            return CART_ERR_INVALID;
        }
        uint16_t sw = 0u, sh = 0u;
        const cart_err_t serr = node_size(ui, node_id, &sw, &sh);
        if (serr != CART_OK) return serr;
        cart_wr_t w = cart_wr_init(resp, *resp_io_len);
        cart_ui_size_encode(&w, sw, sh);
        if (w.bad) return CART_ERR_OVERFLOW;
        *resp_io_len = w.len;
        return CART_OK;
    }
    if (op != CART_UI_OP_GET_METRICS || req_len != 0u || !resp || !resp_io_len) return CART_ERR_INVALID;
    cart_wr_t w = cart_wr_init(resp, *resp_io_len);
    cart_ui_metrics_encode(&w, &ui->metrics);
    if (w.bad) return CART_ERR_OVERFLOW;
    *resp_io_len = w.len;
    return CART_OK;
}

static void ui_unload(void *ctx, cart_host_t *host, uint32_t old_app_gen)
{
    (void)host; (void)old_app_gen;
    stub_ui_t *ui = (stub_ui_t *)ctx;
    drop_surfaces(&ui->tree);
    ui->tree.count = 0u;
}

void stub_ui_init(stub_ui_t *ui, const cart_sys_hal_t *sys)
{
    memset(ui, 0, sizeof(*ui));
    ui->sys = *sys;
    ui->metrics = (cart_ui_metrics_t){
        .width = 480u, .height = 800u, .dpi = 220u, .caps = CART_UI_CAP_GRAY | CART_UI_CAP_TOUCH
    };
    ui->svc = (cart_service_t){
        .name = CART_UI_SERVICE, .version = CART_UI_VERSION, .ctx = ui,
        .call_sync = ui_call, .on_app_unload = ui_unload
    };
}

const stub_ui_node_t *stub_ui_find(const stub_ui_t *ui, uint32_t id)
{
    const uint32_t i = find(&ui->tree, id);
    return i < ui->tree.count ? &ui->tree.node[i] : NULL;
}

const stub_ui_node_t *stub_ui_child(const stub_ui_t *ui, uint32_t parent, uint32_t nth)
{
    for (uint32_t i = 0u; i < ui->tree.count; ++i) {
        if (ui->tree.node[i].parent == parent && nth-- == 0u) return &ui->tree.node[i];
    }
    return NULL;
}

void stub_ui_emit(const stub_ui_t *ui, hl_env_t *env, const cart_ui_event_t *ev)
{
    const cart_event_t out = cart_ui_event_encode(ev, ui->svc_id, cart_host_app_gen(env->host));
    assert(cart_post_event(env->host, &out) == CART_OK);
}
