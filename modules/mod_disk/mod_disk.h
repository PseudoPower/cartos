#ifndef CARTOS_MOD_DISK_H
#define CARTOS_MOD_DISK_H

/* disk v1 over what the host can do with its card and its USB port. Main thread
 * only. The caller provides the memory. lend and take_back run in mod_disk_tick(), so
 * they may take longer than an application is given for one event. */
#include "cart_disk_v1.h"
#include "cart_host.h"

#define MOD_DISK_LOOK_MS 200u /* while it is lent */

typedef struct {
    void *ctx;
    cart_disk_state_t (*state)(void *ctx);
    /* Ends everything that reads the card first. */
    cart_err_t (*lend)(void *ctx);
    void (*take_back)(void *ctx); /* may not return */
} mod_disk_port_t;

typedef struct {
    mod_disk_port_t   port;
    cart_disk_state_t told;
    uint32_t          app_gen; /* which asked */
    uint32_t          req_id;
    bool              asked, lent, take; /* LEND waits; done; to be taken back */
} mod_disk_t;

void           mod_disk_init(mod_disk_t *d, const mod_disk_port_t *port);
cart_service_t mod_disk_service(mod_disk_t *d);
bool           mod_disk_is_lent(const mod_disk_t *d);
/* Lends and takes back, and tells the application in front about changes.
 * Milliseconds until the next look. */
uint32_t       mod_disk_tick(mod_disk_t *d, cart_host_t *host);

#endif /* CARTOS_MOD_DISK_H */
