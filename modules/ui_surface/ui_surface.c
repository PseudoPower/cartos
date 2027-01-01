#include "ui_surface.h"
#include "cart_ui_v1.h"

#include <stdatomic.h>
#include <string.h>

typedef struct {
    cart_surface_desc_t desc; /* first: also the address passed to retain/release */
    cart_sys_hal_t sys;
    cart_mem_ledger_t *ledger;
    cart_mem_ticket_t ticket;
    atomic_uint refs;
    uint8_t pixels[];
} owned_surface_t;

static void retain(const cart_surface_desc_t *s)
{
    owned_surface_t *o = (owned_surface_t *)s;
    atomic_fetch_add(&o->refs, 1u);
}

static void release(const cart_surface_desc_t *s)
{
    owned_surface_t *o = (owned_surface_t *)s;
    if (atomic_fetch_sub(&o->refs, 1u) != 1u) return;
    cart_mem_ledger_t *ledger = o->ledger;
    const cart_mem_ticket_t ticket = o->ticket;
    o->sys.free_fn(o->sys.ctx, o);
    (void)cart_mem_release(ledger, ticket);
}

static void drop(void *ptr, void *ctx)
{
    (void)ctx;
    release((const cart_surface_desc_t *)ptr);
}

cart_err_t ui_upload_surface(const cart_sys_hal_t *sys, cart_host_t *host, cart_mem_account_t account,
                             const uint8_t *req, size_t req_len, uint8_t *resp, size_t *resp_io_len)
{
    if (!resp || !resp_io_len) return CART_ERR_INVALID;
    if (*resp_io_len < CART_UI_SURFACE_RESP_SIZE) return CART_ERR_OVERFLOW;
    cart_ui_surface_head_t head;
    cart_err_t err = cart_ui_surface_decode(req, req_len, &head);
    if (err != CART_OK) return err;

    cart_mem_ledger_t *ledger = cart_host_memory(host);
    cart_mem_ticket_t ticket;
    const size_t bytes = req_len - CART_UI_SURFACE_HEAD_SIZE;
    const size_t total = sizeof(owned_surface_t) + bytes;
    err = cart_mem_reserve(ledger, account, total, &ticket);
    if (err != CART_OK) return err;
    owned_surface_t *o = (owned_surface_t *)sys->alloc_fn(sys->ctx, total);
    err = o ? cart_mem_commit(ledger, ticket, total) : CART_ERR_NOMEM;
    if (err != CART_OK) {
        if (o) sys->free_fn(sys->ctx, o);
        (void)cart_mem_release(ledger, ticket);
        return err;
    }
    o->sys = *sys;
    o->ledger = ledger;
    o->ticket = ticket;
    atomic_init(&o->refs, 1u);
    memcpy(o->pixels, req + CART_UI_SURFACE_HEAD_SIZE, bytes);
    o->desc = (cart_surface_desc_t){
        head.width, head.height, head.stride, head.fmt, head.hint, o->pixels, bytes, retain, release
    };
    const cart_handle_t h = cart_handle_create(host, CART_TYPE_SURFACE, CART_SCOPE_APP, &o->desc, drop, NULL);
    if (h == CART_HANDLE_INVALID) {
        release(&o->desc);
        return CART_ERR_BUSY;
    }
    cart_wr_t w = cart_wr_init(resp, *resp_io_len);
    cart_wr_u32(&w, h);
    *resp_io_len = w.len;
    return CART_OK;
}
