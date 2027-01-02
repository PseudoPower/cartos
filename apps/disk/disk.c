/* Lends the memory card to a computer, so that files can be copied without taking
 * it out. Getting it back while the computer still has it needs a second press. */
#include "cart_disk_v1.h"
#include "cart_ui.h"

typedef struct {
    uint16_t          disk;
    cart_disk_state_t now;
    uint32_t          req;     /* LEND under way, 0 = none */
    cart_err_t        refused; /* what it answered */
    bool              asked;   /* to take it back from the computer */
    uint32_t          line[3], leave, go; /* nodes */
    cart_ui_t         ui;
    uint8_t           batch[1024];
} state_t;

static bool is_lent(const state_t *s) { return s->now >= CART_DISK_WAITING; }

static void explain(const state_t *s, const char *text[3])
{
    text[1] = text[2] = "";
    if (s->refused != CART_OK) {
        text[0] = "没有接上，存储卡还在本机";
        text[1] = "请重试，或者重新开机";
        return;
    }
    switch (s->now) {
    case CART_DISK_NO_CARD:
        text[0] = "没有读到存储卡";
        break;
    case CART_DISK_WAITING:
        text[0] = "等待电脑";
        text[1] = "请用 USB 数据线接上电脑";
        break;
    case CART_DISK_LENT:
        text[0] = s->asked ? "电脑还没有推出磁盘" : "电脑正在使用存储卡";
        text[1] = s->asked ? "现在断开可能损坏文件" : "应用放进 apps，其他随意放";
        text[2] = s->asked ? "请先在电脑上推出" : "用完先在电脑上推出磁盘";
        break;
    case CART_DISK_EJECTED:
        text[0] = "电脑已推出，可以退出了";
        break;
    case CART_DISK_FAILED:
        text[0] = "存储卡读写出错";
        text[1] = "刚才拷贝的文件可能不完整";
        break;
    default:
        text[0] = "让电脑直接读写存储卡";
        text[1] = "接上 USB 数据线，再按“连接”";
        text[2] = "音乐会停，退出后本机会重启";
        break;
    }
}

static cart_err_t show(state_t *s, cart_refresh_hint_t how)
{
    const char *text[3];
    explain(s, text);
    for (uint32_t i = 0u; i < 3u; ++i) cart_ui_text(&s->ui, s->line[i], CART_UI_PROP_TEXT, text[i]);
    cart_ui_text(&s->ui, s->leave, CART_UI_PROP_TEXT, !is_lent(s) ? "返回" : s->asked ? "断开" : "退出");
    cart_ui_text(&s->ui, s->go, CART_UI_PROP_TEXT, s->now == CART_DISK_OURS ? "连接" : s->asked ? "取消" : "");
    return cart_ui_commit(&s->ui, how);
}

static uint32_t centred(cart_ui_t *ui, uint32_t parent)
{
    const uint32_t id = cart_ui_add(ui, CART_UI_TEXT, parent);
    cart_ui_set(ui, id, CART_UI_PROP_ALIGN, 1u);
    return id;
}

static cart_err_t start(state_t *s)
{
    uint16_t ui_svc = 0u;
    cart_err_t err = cart_svc_bind(CART_UI_SERVICE, CART_UI_VERSION, &ui_svc);
    if (err == CART_OK) err = cart_svc_bind(CART_DISK_SERVICE, CART_DISK_VERSION, &s->disk);
    if (err != CART_OK) return err;
    uint8_t resp[CART_DISK_STATE_SIZE];
    size_t len = sizeof(resp);
    err = cart_svc_call(s->disk, CART_DISK_OP_GET, NULL, 0u, resp, &len);
    if (err != CART_OK) return err;
    if (len > sizeof(resp) || !cart_disk_state_decode(resp, len, &s->now)) return CART_ERR_FAULT;

    cart_ui_t *ui = &s->ui;
    cart_ui_init(ui, ui_svc, s->batch, sizeof(s->batch));
    const uint32_t screen = cart_ui_add(ui, CART_UI_SCREEN, 0u);
    cart_ui_text(ui, cart_ui_add(ui, CART_UI_TOP_BAR, screen), CART_UI_PROP_TEXT, "U 盘");
    const uint32_t body = cart_ui_add(ui, CART_UI_COLUMN, screen);
    cart_ui_set(ui, body, CART_UI_PROP_WEIGHT, 1u);
    cart_ui_set(ui, body, CART_UI_PROP_PADDING, 8u);
    cart_ui_set(ui, body, CART_UI_PROP_GAP, 6u);
    for (uint32_t i = 0u; i < 3u; ++i) s->line[i] = centred(ui, body);
    const uint32_t bar = cart_ui_add(ui, CART_UI_KEY_BAR, screen);
    s->leave = cart_ui_add(ui, CART_UI_ROW_BTN, bar);
    cart_ui_set(ui, s->leave, CART_UI_PROP_KEY, CART_KEY_BACK);
    (void)cart_ui_add(ui, CART_UI_ROW_BTN, bar);
    s->go = cart_ui_add(ui, CART_UI_ROW_BTN, bar);
    cart_ui_set(ui, s->go, CART_UI_PROP_KEY, CART_KEY_SELECT);
    return show(s, CART_REFRESH_AUTO);
}

/* True if the application ends with it. */
static bool leave(state_t *s)
{
    if (s->now == CART_DISK_LENT && !s->asked) {
        s->asked = true;
        return false;
    }
    if (is_lent(s)) (void)cart_svc_call(s->disk, CART_DISK_OP_TAKE_BACK, NULL, 0u, NULL, NULL);
    return true;
}

static void go(state_t *s)
{
    if (s->asked) s->asked = false;
    else if (s->now == CART_DISK_OURS && s->req == 0u) {
        s->refused = cart_svc_start(s->disk, CART_DISK_OP_LEND, NULL, 0u, &s->req);
        if (s->refused != CART_OK) s->req = 0u;
    }
}

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev) return CART_APP_WAIT;
    if (ev->type == CART_EV_APP_START) return start(s) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
    cart_disk_state_t told;
    cart_ui_event_t e;
    if (cart_disk_event_decode(ev, s->disk, &told)) {
        s->now = told;
        s->asked = false;
        if (told != CART_DISK_OURS) s->refused = CART_OK;
    } else if (ev->type == CART_EV_ASYNC_DONE && s->req != 0u && ev->arg0 == s->req) {
        s->req = 0u;
        s->refused = (cart_err_t)ev->arg1;
    } else if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_BACK) {
        if (leave(s)) return CART_APP_EXIT;
    } else if ((ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_SELECT) ||
               (cart_ui_event_decode(ev, s->ui.svc_id, &e) && e.kind == CART_UI_EV_CLICK && e.node_id == s->go)) {
        go(s);
    } else {
        return CART_APP_WAIT;
    }
    return show(s, CART_REFRESH_FAST) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
}

const cart_app_entry_t app_disk = {sizeof(state_t), on_event};
