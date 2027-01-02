#include "mod_wifi.h"

void mod_wifi_init(mod_wifi_t *d, const mod_wifi_port_t *port)
{
    *d = (mod_wifi_t){.port = *port};
    port->look(port->ctx, &d->told);
}

static cart_err_t call_sync(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                            const uint8_t *req, size_t len, uint8_t *resp, size_t *resp_len)
{
    (void)host;
    (void)account;
    const mod_wifi_t *d = (const mod_wifi_t *)ctx;
    cart_wifi_info_t info = {0};
    cart_rd_t r = cart_rd_init(req, len);
    if (op == CART_WIFI_OP_GET) {
        if (len != 0u) return CART_ERR_INVALID;
        d->port.look(d->port.ctx, &info);
    } else if (op == CART_WIFI_OP_LIST) {
        const uint32_t index = cart_rd_u32(&r);
        if (!cart_rd_done(&r)) return CART_ERR_INVALID;
        if (!d->port.network(d->port.ctx, index, &info)) return CART_ERR_NOT_FOUND;
    } else {
        return CART_ERR_INVALID;
    }
    cart_wr_t w = cart_wr_init(resp, resp && resp_len ? *resp_len : 0u);
    cart_wifi_info_encode(&w, &info);
    if (w.bad) return CART_ERR_OVERFLOW;
    if (resp_len) *resp_len = w.len;
    return CART_OK;
}

static bool read_job(mod_wifi_job_t *j, const uint8_t *req, size_t len)
{
    cart_rd_t r = cart_rd_init(req, len);
    uint32_t on;
    switch (j->op) {
    case CART_WIFI_OP_SWITCH:
        on = cart_rd_u32(&r);
        j->on = on != 0u;
        return cart_rd_done(&r) && on <= 1u;
    case CART_WIFI_OP_SCAN:   return len == 0u;
    case CART_WIFI_OP_JOIN:   return cart_wifi_join_decode(req, len, j->name, j->key);
    case CART_WIFI_OP_FORGET: return cart_wifi_forget_decode(req, len, j->name);
    default:                  return false;
    }
}

static cart_err_t call_async(void *ctx, cart_host_t *host, cart_mem_account_t account, uint32_t req_id,
                             uint16_t op, const uint8_t *req, size_t len)
{
    (void)host;
    mod_wifi_t *d = (mod_wifi_t *)ctx;
    mod_wifi_job_t j = {.op = op};
    if (!read_job(&j, req, len)) return CART_ERR_INVALID;
    if (d->busy) return CART_ERR_BUSY;
    cart_wifi_info_t now = {0};
    d->port.look(d->port.ctx, &now);
    if ((op == CART_WIFI_OP_SCAN || op == CART_WIFI_OP_JOIN) && now.what == CART_WIFI_OFF) return CART_ERR_STALE;
    const cart_err_t err = d->port.begin(d->port.ctx, &j);
    if (err != CART_OK) return err;
    d->busy = d->asked = true;
    d->app_gen = account.app_gen;
    d->req_id = req_id;
    return CART_OK;
}

static void unload(void *ctx, cart_host_t *host, uint32_t gen)
{
    (void)host;
    mod_wifi_t *d = (mod_wifi_t *)ctx;
    if (d->app_gen == gen) d->asked = false; /* the host answers for it, and the radio goes on */
}

bool mod_wifi_connected(const mod_wifi_t *d) { return d->told.what == CART_WIFI_CONNECTED; }

void mod_wifi_tick(mod_wifi_t *d, cart_host_t *host)
{
    cart_err_t err = CART_OK;
    if (d->busy && d->port.done(d->port.ctx, &err)) {
        if (d->asked) (void)cart_complete_async(host, d->app_gen, d->req_id, err, NULL, 0u, NULL);
        d->busy = d->asked = false;
    }
    cart_wifi_info_t now = {0};
    d->port.look(d->port.ctx, &now);
    if (now.what == d->told.what && now.strength == d->told.strength && strcmp(now.name, d->told.name) == 0) return;
    d->told = now;
    uint16_t svc_id = 0u;
    if (cart_bind_service(host, CART_WIFI_SERVICE, CART_WIFI_VERSION, &svc_id) != CART_OK) return;
    const cart_event_t ev = cart_wifi_event_encode(svc_id);
    (void)cart_post_event(host, &ev);
}

cart_service_t mod_wifi_service(mod_wifi_t *d)
{
    return (cart_service_t){
        .name = CART_WIFI_SERVICE, .version = CART_WIFI_VERSION, .ctx = d,
        .call_sync = call_sync, .call_async = call_async, .on_app_unload = unload
    };
}
