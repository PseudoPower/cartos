#ifndef CARTOS_NATIVE_RUNNER_H
#define CARTOS_NATIVE_RUNNER_H

#include "cart_guest.h"
#include "cart_host.h"
#include "cart_registry.h"

/* Runs trusted in-process C cartridges cooperatively. The "image" is a
 * cart_native_app_entry_t lent by the static loader. One loaded app at a time.
 * load accepts only entries of `reg`, so bytes from any other loader can never
 * be taken for function pointers, whatever their manifest claims. */
typedef struct {
    cart_sys_hal_t                 sys;   /* only alloc_fn and free_fn are used */
    const cart_registry_t         *reg;   /* borrowed, the trusted entries */
    const cart_native_app_entry_t *entry; /* NULL when nothing is loaded */
    void                          *state;
} cart_native_runner_t;

void          cart_native_runner_init(cart_native_runner_t *r, const cart_sys_hal_t *sys,
                                      const cart_registry_t *reg);
cart_runner_t cart_native_runner_interface(cart_native_runner_t *r);

/* Binds the cart_guest.h calls of this thread to a host for one step. */
typedef struct {
    cart_host_t            *host;
    const cart_guest_ops_t *ops;
} cart_guest_ctx_t;

/* Returns the previous binding so the caller can restore it. */
cart_guest_ctx_t cart_guest_native_bind(cart_guest_ctx_t next);

#endif /* CARTOS_NATIVE_RUNNER_H */
