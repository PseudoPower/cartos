#ifndef CARTOS_UI_SURFACE_H
#define CARTOS_UI_SURFACE_H

#include "cart_host.h"

/* Shared implementation of ui.tree SURFACE for backends. */
cart_err_t ui_upload_surface(const cart_sys_hal_t *sys, cart_host_t *host, cart_mem_account_t account,
                             const uint8_t *req, size_t req_len, uint8_t *resp, size_t *resp_io_len);

#endif
