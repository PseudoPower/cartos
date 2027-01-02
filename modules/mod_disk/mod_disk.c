#include "mod_disk.h"

void mod_disk_init(mod_disk_t *d, const mod_disk_port_t *port) { *d = (mod_disk_t){.port = *port}; }

bool mod_disk_is_lent(const mod_disk_t *d) { return d->lent; }

static cart_disk_state_t look(const mod_disk_t *d) { return d->port.state(d->port.ctx); }

static cart_err_t call_sync(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                            const uint8_t *req, size_t len, uint8_t *resp, size_t *resp_len)
{
    (void)host;
    (void)account;
    (void)req;
    mod_disk_t *d = (mod_disk_t *)ctx;
    if (len != 0u) return CART_ERR_INVALID;
    cart_wr_t w = cart_wr_init(resp, resp && resp_len ? *resp_len : 0u);
    switch (op) {
    case CART_DISK_OP_GET:
        if (w.cap < CART_DISK_STATE_SIZE) return CART_ERR_OVERFLOW;
        cart_wr_u32(&w, (uint32_t)look(d));
        break;
    case CART_DISK_OP_TAKE_BACK: d->take = d->lent; break;
    default: return CART_ERR_INVALID;
    }
    if (resp_len) *resp_len = w.len;
    return CART_OK;
}

static cart_err_t call_async(void *ctx, cart_host_t *host, cart_mem_account_t account, uint32_t req_id,
                             uint16_t op, const uint8_t *req, size_t len)
{
    (void)host;
    (void)req;
    mod_disk_t *d = (mod_disk_t *)ctx;
    if (op != CART_DISK_OP_LEND || len != 0u) return CART_ERR_INVALID;
    if (d->asked || d->lent) return CART_ERR_BUSY;
    if (look(d) == CART_DISK_NO_CARD) return CART_ERR_NOT_FOUND;
    d->asked = true;
    d->app_gen = account.app_gen;
    d->req_id = req_id;
    return CART_OK;
}

static void unload(void *ctx, cart_host_t *host, uint32_t gen)
{
    (void)host;
    mod_disk_t *d = (mod_disk_t *)ctx;
    if (d->app_gen != gen) return;
    d->asked = false;
    d->take = d->lent;
}

uint32_t mod_disk_tick(mod_disk_t *d, cart_host_t *host)
{
    if (d->take) {
        d->port.take_back(d->port.ctx);
        d->take = d->lent = false;
    }
    if (d->asked) {
        const cart_err_t err = d->port.lend(d->port.ctx);
        d->asked = false;
        d->lent = err == CART_OK;
        (void)cart_complete_async(host, d->app_gen, d->req_id, err, NULL, 0u, NULL);
    }
    const cart_disk_state_t now = look(d);
    if (now != d->told) {
        d->told = now;
        uint16_t svc_id = 0u;
        if (cart_bind_service(host, CART_DISK_SERVICE, CART_DISK_VERSION, &svc_id) == CART_OK) {
            const cart_event_t ev = cart_disk_event_encode(now, svc_id);
            (void)cart_post_event(host, &ev);
            return 0u;
        }
    }
    return d->lent ? MOD_DISK_LOOK_MS : UINT32_MAX;
}

cart_service_t mod_disk_service(mod_disk_t *d)
{
    return (cart_service_t){
        .name = CART_DISK_SERVICE, .version = CART_DISK_VERSION, .ctx = d,
        .call_sync = call_sync, .call_async = call_async, .on_app_unload = unload
    };
}
