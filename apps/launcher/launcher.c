/* The desktop: the book last read, every application with the reason why it
 * cannot run, and what went wrong with a start. */
#include "cart_catalog.h"
#include "cart_text.h"
#include "cart_ui.h"

#define ROWS   8u
#define READER "inkbook_reader"
#define SETTINGS "settings"

typedef struct {
    uint16_t            catalog;
    uint32_t            screen;
    uint32_t            resume;
    uint32_t            settings; /* button over a key, 0 = none */
    uint32_t            list;
    uint32_t            row[ROWS];
    char                id[ROWS][CART_APP_ID_MAX];
    uint32_t            card; /* failure, 0 = none */
    uint32_t            card_ok;
    cart_ui_t           ui;
    cart_catalog_page_t page;
    cart_catalog_item_t item;
    uint8_t             raw[CART_CATALOG_BUF(1u)];
    char                line[128];
    uint8_t             batch[2048];
} state_t;

static void kib(cart_text_t *t, uint32_t bytes)
{
    cart_text_u32(t, bytes / 1024u + (bytes % 1024u != 0u ? 1u : 0u));
    cart_text_add(t, " KiB");
}

static void limits(cart_text_t *t, const char *what, uint32_t needed, uint32_t there)
{
    cart_text_add(t, what);
    cart_text_add(t, "不足，需要 ");
    kib(t, needed);
    cart_text_add(t, "，可用 ");
    kib(t, there);
}

/* Why an application cannot start, in words. */
static const char *explain(state_t *s, uint32_t reason, const char *service, uint32_t expected,
                           uint32_t actual, int32_t io_err)
{
    cart_text_t t = cart_text(s->line, sizeof(s->line));
    switch (reason) {
    case CART_PF_OK: break;
    case CART_PF_LOAD_ERROR:
        cart_text_add(&t, io_err == (int32_t)CART_ERR_NOT_FOUND ? "没有安装" : "文件损坏或读取失败");
        break;
    case CART_PF_ABI_MISMATCH:
    case CART_PF_ARCH_MISMATCH:   cart_text_add(&t, "与本机系统不兼容"); break;
    case CART_PF_RAM_EXCEEDED:    limits(&t, "运行内存", expected, actual); break;
    case CART_PF_IMAGE_EXCEEDED:  limits(&t, "程序空间", expected, actual); break;
    case CART_PF_HOST_MEMORY_EXCEEDED: limits(&t, "内存", expected, actual); break;
    case CART_PF_SVC_MISSING:
    case CART_PF_SVC_VER_MISMATCH:
        cart_text_add(&t, reason == CART_PF_SVC_MISSING ? "缺少服务 " : "服务版本不符：");
        cart_text_add(&t, service);
        cart_text_add(&t, " v");
        cart_text_u32(&t, expected);
        break;
    case CART_PF_SVC_DENIED:
        cart_text_add(&t, "没有权限使用 ");
        cart_text_add(&t, service);
        break;
    default:                      cart_text_add(&t, "应用清单有误"); break;
    }
    return s->line;
}

static cart_err_t count_apps(state_t *s, uint32_t *out, bool *reads, bool *sets)
{
    *out = 0u;
    *reads = *sets = false;
    do {
        const cart_err_t err = cart_catalog_fetch(s->catalog, *out, 1u, s->raw, sizeof(s->raw), &s->page);
        if (err != CART_OK) return err;
        *out = s->page.head.next_offset;
        if (!cart_catalog_next(&s->page, &s->item)) continue;
        if (strcmp(s->item.id, READER) == 0) *reads = true;
        if (strcmp(s->item.id, SETTINGS) == 0) *sets = true;
    } while (!cart_catalog_last(&s->page));
    return CART_OK;
}

static uint32_t add_key(cart_ui_t *ui, uint32_t bar, const char *text, uint32_t key)
{
    const uint32_t id = cart_ui_add(ui, CART_UI_ROW_BTN, bar);
    cart_ui_text(ui, id, CART_UI_PROP_TEXT, text);
    cart_ui_set(ui, id, CART_UI_PROP_KEY, key);
    return id;
}

static cart_err_t start(state_t *s)
{
    uint16_t ui_svc = 0u;
    uint32_t count = 0u;
    bool reads = false, sets = false;
    cart_err_t err = cart_svc_bind(CART_UI_SERVICE, CART_UI_VERSION, &ui_svc);
    if (err == CART_OK) err = cart_svc_bind(CART_CATALOG_SERVICE, CART_CATALOG_VERSION, &s->catalog);
    if (err == CART_OK) err = count_apps(s, &count, &reads, &sets);
    if (err != CART_OK) return err;

    cart_ui_t *ui = &s->ui;
    cart_ui_init(ui, ui_svc, s->batch, sizeof(s->batch));
    cart_ui_metrics_t m;
    err = cart_ui_metrics(ui, &m);
    if (err != CART_OK) return err;
    const bool compact = m.height <= CART_UI_COMPACT_HEIGHT;
    s->screen = cart_ui_add(ui, CART_UI_SCREEN, 0u);
    cart_ui_text(ui, cart_ui_add(ui, CART_UI_TOP_BAR, s->screen), CART_UI_PROP_TEXT, "CartOS");
    if (!compact || reads) {
        s->resume = cart_ui_add(ui, CART_UI_ROW_BTN, s->screen);
        cart_ui_text(ui, s->resume, CART_UI_PROP_TEXT, "继续阅读");
    }
    if (!compact) {
        const uint32_t box = cart_ui_add(ui, CART_UI_COLUMN, s->screen);
        cart_ui_set(ui, box, CART_UI_PROP_PADDING, 24u);
        const uint32_t head = cart_ui_add(ui, CART_UI_TEXT, box);
        cart_ui_text(ui, head, CART_UI_PROP_TEXT, "应用");
        cart_ui_set(ui, head, CART_UI_PROP_STYLE, 2u);
    }
    s->list = cart_ui_add(ui, CART_UI_LIST_VIEW, s->screen);
    cart_ui_set(ui, s->list, CART_UI_PROP_ITEM_COUNT, count);
    cart_ui_set(ui, s->list, CART_UI_PROP_PAGE_SIZE, ROWS);
    for (uint32_t i = 0u; i < ROWS; ++i) {
        s->row[i] = cart_ui_add(ui, CART_UI_ROW_BTN, s->list);
        cart_ui_set(ui, s->row[i], CART_UI_PROP_ITEM_INDEX, UINT32_MAX); /* nowhere */
    }
    if (compact) {
        const uint32_t bar = cart_ui_add(ui, CART_UI_KEY_BAR, s->screen);
        (void)cart_ui_add(ui, CART_UI_ROW_BTN, bar); /* nothing above the first key */
        (void)add_key(ui, bar, "上移", CART_KEY_UP);
        (void)add_key(ui, bar, "打开", CART_KEY_SELECT);
        (void)add_key(ui, bar, "下移", CART_KEY_DOWN);
        if (sets) s->settings = add_key(ui, bar, "设置", 0u);
    }
    return cart_ui_commit(ui, CART_REFRESH_FULL);
}

/* The list turned to another page. */
static cart_err_t fill(state_t *s, uint32_t first, uint32_t count)
{
    for (uint32_t i = 0u; i < ROWS; ++i) {
        bool there = i < count;
        if (there) {
            const cart_err_t err =
                cart_catalog_fetch(s->catalog, first + i, 1u, s->raw, sizeof(s->raw), &s->page);
            if (err != CART_OK) return err;
            there = cart_catalog_next(&s->page, &s->item);
        }
        cart_ui_set(&s->ui, s->row[i], CART_UI_PROP_ITEM_INDEX, there ? first + i : UINT32_MAX);
        if (!there) {
            s->id[i][0] = '\0';
            continue;
        }
        const cart_catalog_item_t *it = &s->item;
        memcpy(s->id[i], it->id, sizeof(s->id[i]));
        cart_ui_text(&s->ui, s->row[i], CART_UI_PROP_TEXT, it->name);
        cart_ui_text(&s->ui, s->row[i], CART_UI_PROP_DETAIL,
                     explain(s, it->reason, it->detail, it->expected, it->actual, it->io_err));
        cart_ui_set(&s->ui, s->row[i], CART_UI_PROP_ENABLED, it->reason == CART_PF_OK ? 1u : 0u);
    }
    return cart_ui_commit(&s->ui, CART_REFRESH_AUTO);
}

static cart_err_t close_card(state_t *s)
{
    if (s->card == 0u) return CART_OK;
    cart_ui_remove(&s->ui, s->card);
    s->card = s->card_ok = 0u;
    return cart_ui_commit(&s->ui, CART_REFRESH_AUTO);
}

static cart_err_t open_card(state_t *s, const char *text)
{
    cart_ui_t *ui = &s->ui;
    if (s->card != 0u) cart_ui_remove(ui, s->card);
    s->card = cart_ui_add(ui, CART_UI_MODAL_CARD, s->screen);
    cart_ui_text(ui, s->card, CART_UI_PROP_TEXT, "无法启动");
    cart_ui_text(ui, cart_ui_add(ui, CART_UI_TEXT, s->card), CART_UI_PROP_TEXT, text);
    s->card_ok = cart_ui_add(ui, CART_UI_ROW_BTN, s->card);
    cart_ui_text(ui, s->card_ok, CART_UI_PROP_TEXT, "知道了");
    return cart_ui_commit(ui, CART_REFRESH_AUTO);
}

static cart_err_t launch(state_t *s, const char *id)
{
    const cart_err_t err = cart_launch_app(id, NULL, 0u);
    if (err == CART_OK || err == CART_ERR_BUSY) return CART_OK; /* busy: a start is under way */
    return open_card(s, explain(s, CART_PF_LOAD_ERROR, "", 0u, 0u, (int32_t)err));
}

static cart_err_t failed(state_t *s, const cart_event_t *ev)
{
    cart_launch_fail_payload_t why;
    if (ev->payload_len != sizeof(why)) return open_card(s, "原因不明");
    memcpy(&why, ev->payload, sizeof(why));
    why.detail_name[sizeof(why.detail_name) - 1u] = '\0';
    return open_card(s, explain(s, ev->arg0, why.detail_name, why.expected, why.actual, ev->arg1));
}

static cart_err_t touched(state_t *s, const cart_ui_event_t *e)
{
    if (e->node_id == s->list && e->kind == CART_UI_EV_LIST_REQUEST_RANGE) return fill(s, e->start, e->count);
    if (s->card != 0u && ((e->node_id == s->card && e->kind == CART_UI_EV_SHEET_DISMISSED) ||
                          (e->node_id == s->card_ok && e->kind == CART_UI_EV_CLICK))) {
        return close_card(s);
    }
    if (e->kind != CART_UI_EV_CLICK) return CART_OK;
    if (s->settings != 0u && e->node_id == s->settings) return launch(s, SETTINGS);
    if (e->node_id == s->resume) return launch(s, READER); /* opens its usual book */
    for (uint32_t i = 0u; i < ROWS; ++i) {
        if (e->node_id == s->row[i] && s->id[i][0] != '\0') return launch(s, s->id[i]);
    }
    return CART_OK;
}

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev) return CART_APP_WAIT;
    cart_err_t err = CART_OK;
    cart_ui_event_t e;
    if (ev->type == CART_EV_APP_START) err = start(s);
    else if (ev->type == CART_EV_LAUNCH_FAILED) err = failed(s, ev);
    else if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_BACK) err = close_card(s);
    else if (cart_ui_event_decode(ev, s->ui.svc_id, &e)) err = touched(s, &e);
    return err == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
}

const cart_app_entry_t app_desktop = {sizeof(state_t), on_event};
