#include "cart_file_picker.h"

#define NOWHERE UINT32_MAX

/* ---- Paths ---- */

size_t cart_path_parent(const char *path)
{
    size_t n = strlen(path);
    while (n != 0u && path[n - 1u] != '/') --n;
    return n != 0u ? n - 1u : 0u;
}

const char *cart_path_name(const char *path)
{
    const size_t n = cart_path_parent(path);
    return path[n] == '/' ? path + n + 1u : path;
}

size_t cart_path_stem(const char *name)
{
    const size_t n = strlen(name);
    for (size_t i = n; i > 1u && n - i < 8u; --i) {
        if (name[i - 1u] == '.') return i - 1u;
    }
    return n;
}

/* ---- Service ---- */

static void start_open(cart_picker_t *p)
{
    p->count = 0u;
    p->at = 0u;
    p->current = NOWHERE;
    p->truncated = false;
    p->req_id = 0u;
    cart_wr_t w = cart_wr_init(p->io, sizeof(p->io));
    cart_files_open_encode(&w, p->types, p->dir, strlen(p->dir));
    p->err = w.bad ? CART_ERR_INVALID : cart_svc_start(p->svc_id, CART_FILES_OP_OPEN, w.buf, w.len, &p->req_id);
    if (p->err != CART_OK) p->req_id = 0u;
}

/* name is not terminated and may be in io */
static uint32_t find(const cart_picker_t *p, const char *name, size_t n)
{
    uint8_t resp[4];
    size_t len = sizeof(resp);
    if (p->count == 0u || n == 0u ||
        cart_svc_call(p->svc_id, CART_FILES_OP_FIND, (const uint8_t *)name, n, resp, &len) != CART_OK) {
        return NOWHERE;
    }
    cart_rd_t r = cart_rd_init(resp, len);
    const uint32_t at = cart_rd_u32(&r);
    return cart_rd_done(&r) && at < p->count ? at : NOWHERE;
}

/* One entry, its name in io. False if there is none. */
static bool fetch(cart_picker_t *p, uint32_t index, cart_files_item_t *it)
{
    uint8_t req[CART_FILES_REQ_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_files_req_encode(&w, index, 1u);
    size_t len = sizeof(p->io);
    if (cart_svc_call(p->svc_id, CART_FILES_OP_LIST, req, sizeof(req), p->io, &len) != CART_OK || len > sizeof(p->io)) {
        return false;
    }
    cart_files_head_t h;
    cart_rd_t r = cart_rd_init(p->io, len);
    return cart_files_head_decode(&r, &h) && h.count == 1u && cart_files_item_decode(&r, it);
}

static uint32_t find_marked(const cart_picker_t *p)
{
    if (!p->marked || p->marked[0] == '\0') return NOWHERE;
    const size_t n = cart_path_parent(p->marked);
    if (strlen(p->dir) != n || memcmp(p->dir, p->marked, n) != 0) return NOWHERE;
    const char *name = cart_path_name(p->marked);
    return find(p, name, strlen(name));
}

/* Starts reading dir, to open at name once done. */
static void browse(cart_picker_t *p, const char *name, size_t len)
{
    if (len > CART_FILES_NAME_MAX) len = 0u;
    if (len != 0u) memmove(p->target, name, len);
    p->target[len] = '\0';
    start_open(p);
    if (p->err != CART_OK && p->try_top) {
        p->try_top = false;
        p->dir[0] = '\0';
        p->target[0] = '\0';
        start_open(p);
    }
}

/* dir/item to out, which may be dir itself. False if that is too long. */
static bool join(const cart_picker_t *p, char *out, const cart_files_item_t *it)
{
    size_t n = strlen(p->dir);
    if (n + 1u + it->len >= CART_PICKER_PATH_CAP) return false;
    memmove(out, p->dir, n);
    if (n != 0u) out[n++] = '/';
    memcpy(out + n, it->name, it->len);
    out[n + it->len] = '\0';
    return true;
}

bool cart_picker_init(cart_picker_t *p, const char *types, uint32_t rows)
{
    p->types = types;
    p->rows = rows < CART_PICKER_ROWS ? rows : CART_PICKER_ROWS;
    p->current = NOWHERE;
    p->req_id = 0u;
    p->try_top = false;
    p->target[0] = '\0';
    if (cart_svc_bind(CART_FILES_SERVICE, CART_FILES_VERSION, &p->svc_id) != CART_OK) p->svc_id = 0u;
    return p->svc_id != 0u;
}

void cart_picker_open(cart_picker_t *p, const char *path)
{
    const size_t n = cart_path_parent(path);
    const char *name = cart_path_name(path);
    if (p->svc_id == 0u || n >= sizeof(p->dir)) return;
    memmove(p->dir, path, n);
    p->dir[n] = '\0';
    p->try_top = n != 0u;
    browse(p, name, strlen(name));
}

bool cart_picker_first(cart_picker_t *p)
{
    cart_files_item_t it;
    for (uint32_t i = 0u; i < p->count && fetch(p, i, &it); ++i) {
        if (it.kind == CART_FILES_FILE) return join(p, p->path, &it);
    }
    return false;
}

const char *cart_picker_problem(const cart_picker_t *p)
{
    if (p->req_id != 0u) return NULL;
    switch (p->err) {
    case CART_OK:            break;
    case CART_ERR_NOT_FOUND: return p->dir[0] == '\0' ? "没有存储卡" : "找不到这个文件夹";
    default:                 return "读取文件夹失败";
    }
    return p->count == 0u ? "这里没有能打开的文件" : p->truncated ? "文件太多，没有列全" : NULL;
}

/* ---- Interface ---- */

static void add_list(cart_picker_t *p, cart_ui_t *ui)
{
    p->list = cart_ui_add(ui, CART_UI_LIST_VIEW, p->parent);
    cart_ui_set(ui, p->list, CART_UI_PROP_ITEM_COUNT, p->count);
    cart_ui_set(ui, p->list, CART_UI_PROP_PAGE_SIZE, p->rows);
    if (p->at != 0u) cart_ui_set(ui, p->list, CART_UI_PROP_ITEM_INDEX, p->at);
    for (uint32_t i = 0u; i < p->rows; ++i) {
        /* Not more than needed: a list without a count shows all it has. */
        p->row[i] = (cart_picker_row_t){i < p->count ? cart_ui_add(ui, CART_UI_ROW_BTN, p->list) : 0u, NOWHERE, false};
        if (p->row[i].node == 0u) continue;
        cart_ui_set(ui, p->row[i].node, CART_UI_PROP_ITEM_INDEX, NOWHERE);
    }
}

static void set_key(const cart_picker_t *p, cart_ui_t *ui, uint32_t i, const char *text, uint32_t key)
{
    if (p->key[i] == 0u) return;
    cart_ui_text(ui, p->key[i], CART_UI_PROP_TEXT, text);
    cart_ui_set(ui, p->key[i], CART_UI_PROP_KEY, key);
}

static void show_folder(const cart_picker_t *p, cart_ui_t *ui)
{
    if (p->page == 0u) return;
    const char *problem = cart_picker_problem(p);
    const bool show_dir = p->dir[0] != '\0' && !(p->req_id != 0u && p->try_top);
    cart_ui_text(ui, p->title, CART_UI_PROP_TEXT,
                 problem ? problem : show_dir ? cart_path_name(p->dir) : p->top);
    set_key(p, ui, 0u, show_dir ? "上级" : "桌面", CART_KEY_BACK);
}

void cart_picker_list(cart_picker_t *p, cart_ui_t *ui, uint32_t parent)
{
    p->parent = parent;
    add_list(p, ui);
}

void cart_picker_page(cart_picker_t *p, cart_ui_t *ui, uint32_t parent, const char *top)
{
    cart_ui_metrics_t m;
    const bool keys = cart_ui_metrics(ui, &m) == CART_OK && (m.caps & (uint32_t)CART_UI_CAP_KEYS) != 0u;
    p->top = top;
    p->page = cart_ui_add(ui, CART_UI_COLUMN, parent);
    cart_ui_set(ui, p->page, CART_UI_PROP_WEIGHT, 1u);
    p->title = cart_ui_add(ui, CART_UI_TOP_BAR, p->page);
    const uint32_t middle = cart_ui_add(ui, CART_UI_COLUMN, p->page);
    cart_ui_set(ui, middle, CART_UI_PROP_WEIGHT, 1u);
    const uint32_t bar = cart_ui_add(ui, CART_UI_KEY_BAR, p->page);
    for (uint32_t i = 0u; i < (keys ? CART_PICKER_KEYS : 1u); ++i) p->key[i] = cart_ui_add(ui, CART_UI_ROW_BTN, bar);
    set_key(p, ui, 1u, "上一页", CART_KEY_LEFT);
    set_key(p, ui, 2u, "打开", CART_KEY_SELECT);
    set_key(p, ui, 3u, "下一页", CART_KEY_RIGHT);
    cart_picker_list(p, ui, middle);
    show_folder(p, ui);
}

void cart_picker_remove(cart_picker_t *p, cart_ui_t *ui)
{
    if (p->list != 0u) cart_ui_remove(ui, p->page != 0u ? p->page : p->list);
    p->page = p->title = p->list = 0u;
    p->req_id = 0u;
    p->try_top = false;
    memset(p->key, 0, sizeof(p->key));
}

static void show_detail(cart_picker_t *p, cart_ui_t *ui, const cart_picker_row_t *r, const cart_files_item_t *it)
{
    char kind[9];
    size_t n = 0u;
    if (r->is_dir) {
        cart_ui_text(ui, r->node, CART_UI_PROP_DETAIL, "文件夹");
        return;
    }
    if (r->index == p->current) {
        cart_ui_text(ui, r->node, CART_UI_PROP_DETAIL, "当前");
        return;
    }
    const size_t dot = p->endings ? cart_path_stem(it->name) : it->len;
    for (size_t i = dot + 1u; i < it->len && n < sizeof(kind) - 1u; ++i, ++n) {
        const char c = it->name[i];
        kind[n] = (char)(c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c);
    }
    cart_ui_put_text(&ui->w, r->node, CART_UI_PROP_DETAIL, kind, n);
}

/* The list turned to another page, or to another folder. Long names, so every
 * row is a batch. */
static cart_err_t fill(cart_picker_t *p, cart_ui_t *ui, uint32_t first, uint32_t count)
{
    for (uint32_t i = 0u; i < p->rows; ++i) {
        cart_picker_row_t *r = &p->row[i];
        if (r->node == 0u) break;
        cart_files_item_t it;
        /* Nothing if the folder has gone away meanwhile. */
        r->index = i < count && fetch(p, first + i, &it) ? first + i : NOWHERE;
        cart_ui_set(ui, r->node, CART_UI_PROP_ITEM_INDEX, r->index);
        if (r->index == NOWHERE) continue;
        ((char *)(uintptr_t)it.name)[it.len] = '\0'; /* there is room behind it in io */
        r->is_dir = it.kind == CART_FILES_DIR;
        cart_ui_put_text(&ui->w, r->node, CART_UI_PROP_TEXT, it.name,
                         r->is_dir || p->types[0] == '\0' ? it.len : cart_path_stem(it.name));
        show_detail(p, ui, r, &it);
        const cart_err_t err = cart_ui_commit(ui, CART_REFRESH_AUTO);
        if (err != CART_OK) return err;
    }
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

void cart_picker_mark(cart_picker_t *p, cart_ui_t *ui, const char *path)
{
    const uint32_t old = p->current;
    p->marked = path;
    if (p->svc_id == 0u || p->req_id != 0u) return;
    p->current = find_marked(p);
    if (p->current == old || p->list == 0u) return;
    for (uint32_t i = 0u; i < p->rows; ++i) {
        cart_files_item_t it;
        const cart_picker_row_t *r = &p->row[i];
        if (r->index == NOWHERE || (r->index != old && r->index != p->current) || !fetch(p, r->index, &it)) continue;
        ((char *)(uintptr_t)it.name)[it.len] = '\0';
        show_detail(p, ui, r, &it);
    }
}

static void moved(cart_picker_t *p, cart_ui_t *ui)
{
    cart_ui_remove(ui, p->list);
    add_list(p, ui);
    show_folder(p, ui);
}

static cart_picker_result_t opened(cart_picker_t *p, cart_ui_t *ui, const cart_event_t *ev)
{
    if (p->req_id == 0u || ev->arg0 != p->req_id) return CART_PICKER_NONE;
    p->req_id = 0u;
    cart_err_t err = (cart_err_t)ev->arg1;
    cart_files_info_t info = {0u, 0u};
    if (err == CART_OK &&
        (ev->payload_len > CART_FILES_INFO_SIZE || !cart_files_info_decode(ev->payload, ev->payload_len, &info))) {
        err = CART_ERR_FAULT;
    }
    if (err != CART_OK && p->try_top) {
        p->try_top = false;
        p->dir[0] = '\0';
        browse(p, "", 0u);
        if (p->req_id != 0u) return CART_PICKER_DONE;
        err = p->err;
    }
    p->try_top = false;
    p->err = err;
    p->count = err == CART_OK ? info.count : 0u;
    p->truncated = err == CART_OK && info.flags != 0u;
    p->at = err == CART_OK ? find(p, p->target, strlen(p->target)) : NOWHERE;
    if (p->at == NOWHERE) p->at = 0u;
    p->current = err == CART_OK ? find_marked(p) : NOWHERE;
    if (p->list != 0u) moved(p, ui);
    return CART_PICKER_MOVED;
}

bool cart_picker_up(cart_picker_t *p, cart_ui_t *ui)
{
    if (p->svc_id == 0u || p->dir[0] == '\0') return false;
    const char *name = cart_path_name(p->dir); /* the folder just left */
    const size_t len = strlen(name);
    p->try_top = false;
    p->dir[cart_path_parent(p->dir)] = '\0';
    browse(p, name, len);
    if (p->req_id == 0u && p->list != 0u) moved(p, ui);
    return true;
}

cart_picker_result_t cart_picker_event(cart_picker_t *p, cart_ui_t *ui, const cart_event_t *ev)
{
    if (!ev) return CART_PICKER_NONE;
    if (ev->type == CART_EV_ASYNC_DONE) return opened(p, ui, ev);
    cart_ui_event_t e;
    if (p->list == 0u || !cart_ui_event_decode(ev, ui->svc_id, &e)) return CART_PICKER_NONE;
    if (e.kind == CART_UI_EV_LIST_REQUEST_RANGE) {
        if (e.node_id != p->list) return CART_PICKER_NONE;
        p->err = fill(p, ui, e.start, e.count);
        return p->err == CART_OK ? CART_PICKER_DONE : CART_PICKER_FAILED;
    }
    if (e.kind != CART_UI_EV_CLICK) return CART_PICKER_NONE;
    for (uint32_t i = 0u; i < p->rows; ++i) {
        cart_files_item_t it;
        if (e.node_id != p->row[i].node) continue;
        if (p->row[i].index == NOWHERE || !fetch(p, p->row[i].index, &it)) return CART_PICKER_DONE;
        if (!join(p, it.kind == CART_FILES_DIR ? p->dir : p->path, &it)) return CART_PICKER_DONE;
        if (it.kind != CART_FILES_DIR) return CART_PICKER_PICKED;
        p->try_top = false;
        browse(p, "", 0u);
        if (p->req_id != 0u) return CART_PICKER_DONE;
        moved(p, ui);
        return CART_PICKER_MOVED;
    }
    return CART_PICKER_NONE;
}
