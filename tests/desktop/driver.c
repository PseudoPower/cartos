#include "driver.h"

#include "cart_guest.h"

enum { DRV_CALL = 1000, DRV_START, DRV_DROP, DRV_LAUNCH };

static hl_env_t     *g_env;
static const char   *g_service;
static drv_result_t  g_slot[8];
static uint32_t      g_count[16];
static cart_event_t  g_last[16];
static struct {
    uint16_t       op;
    const uint8_t *req;
    size_t         len;
    uint8_t       *resp;
    size_t        *resp_len;
    uint32_t       slot;
    cart_handle_t  handle;
    const char    *app;
    cart_err_t     err;
    bool           ran;
} g_cmd;

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    uint16_t *svc = (uint16_t *)state;
    if (!ev) return CART_APP_WAIT;
    if (ev->type == CART_EV_APP_START) {
        return cart_svc_bind(g_service, 1u, svc) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
    }
    if (ev->type < 16u) {
        ++g_count[ev->type];
        g_last[ev->type] = *ev;
    }
    if (ev->type == CART_EV_ASYNC_DONE) {
        for (uint32_t i = 0u; i < 8u; ++i) {
            drv_result_t *s = &g_slot[i];
            if (s->req_id != ev->arg0 || s->done) continue;
            s->done = true;
            s->err = (cart_err_t)ev->arg1;
            s->handle = ev->handle;
            s->len = ev->payload_len;
            memcpy(s->payload, ev->payload, ev->payload_len);
            return CART_APP_WAIT;
        }
        assert(false && "answer to a slot that was used again");
    }
    if (ev->type != CART_EV_KEY) return CART_APP_WAIT;
    g_cmd.ran = true;
    switch (ev->arg0) {
    case DRV_CALL:
        g_cmd.err = cart_svc_call(*svc, g_cmd.op, g_cmd.req, g_cmd.len, g_cmd.resp, g_cmd.resp_len);
        break;
    case DRV_START:
        g_cmd.err = cart_svc_start(*svc, g_cmd.op, g_cmd.req, g_cmd.len, &g_slot[g_cmd.slot].req_id);
        break;
    case DRV_DROP:
        g_cmd.err = cart_handle_drop(g_cmd.handle);
        break;
    default:
        g_cmd.err = cart_launch_app(g_cmd.app, NULL, 0u);
        break;
    }
    return CART_APP_WAIT;
}

static const cart_app_entry_t entry = {sizeof(uint16_t), on_event};
static const cart_manifest_t m_home = {.id = "home", .abi_ver = 1u, .arch = CART_ARCH_NATIVE, .ram_bytes = 1024u};
static const cart_manifest_t m_b = {.id = "b", .abi_ver = 1u, .arch = CART_ARCH_NATIVE, .ram_bytes = 1024u};
static const cart_static_app_t apps[] = {{"home", "Home", &m_home, &entry, true, NULL, NULL}, {"b", "B", &m_b, &entry, true, NULL, NULL}};
const cart_registry_t drv_registry = {apps, 2u};

void drv_begin(hl_env_t *env, const char *service)
{
    g_env = env;
    g_service = service;
    memset(g_slot, 0, sizeof(g_slot));
    memset(g_count, 0, sizeof(g_count));
}

static cart_err_t obey(uint32_t what)
{
    g_cmd.ran = false;
    hl_post(g_env, CART_EV_KEY, what, 0);
    (void)hl_settle(g_env);
    assert(g_cmd.ran);
    return g_cmd.err;
}

cart_err_t drv_call(uint16_t op, const uint8_t *req, size_t len, uint8_t *resp, size_t *resp_len)
{
    g_cmd.op = op;
    g_cmd.req = req;
    g_cmd.len = len;
    g_cmd.resp = resp;
    g_cmd.resp_len = resp_len;
    return obey(DRV_CALL);
}

cart_err_t drv_start(uint32_t slot, uint16_t op, const uint8_t *req, size_t len)
{
    assert(slot < 8u);
    memset(&g_slot[slot], 0, sizeof(g_slot[slot]));
    g_cmd.op = op;
    g_cmd.req = req;
    g_cmd.len = len;
    g_cmd.slot = slot;
    return obey(DRV_START);
}

const drv_result_t *drv_result(uint32_t slot)
{
    (void)hl_settle(g_env);
    return &g_slot[slot];
}

void drv_drop(cart_handle_t h)
{
    g_cmd.handle = h;
    assert(obey(DRV_DROP) == CART_OK);
}

void drv_launch(const char *app_id)
{
    g_cmd.app = app_id;
    assert(obey(DRV_LAUNCH) == CART_OK);
    (void)hl_settle(g_env);
}

uint32_t drv_events(uint16_t type) { return g_count[type]; }
const cart_event_t *drv_last(uint16_t type) { return g_count[type] ? &g_last[type] : NULL; }
