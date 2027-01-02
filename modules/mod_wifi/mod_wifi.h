#ifndef CARTOS_MOD_WIFI_H
#define CARTOS_MOD_WIFI_H

/* wifi v1 over what the host can do with its radio. Main thread only, and so is the
 * port, which must not wait: what takes time goes on elsewhere, and the host calls
 * mod_wifi_tick() soon after anything has changed. The caller provides the memory. */
#include "cart_host.h"
#include "cart_wifi_v1.h"

typedef struct {
    uint16_t op;  /* CART_WIFI_OP_SWITCH and later */
    bool     on;  /* SWITCH */
    char     name[CART_WIFI_NAME_MAX + 1u];
    char     key[CART_WIFI_KEY_MAX + 1u]; /* never to a log */
} mod_wifi_job_t;

typedef struct {
    void *ctx;
    void (*look)(void *ctx, cart_wifi_info_t *out);
    bool (*network)(void *ctx, uint32_t index, cart_wifi_info_t *out); /* see LIST */
    /* Starts it; the job is copied. Not before done() has told of the one before. */
    cart_err_t (*begin)(void *ctx, const mod_wifi_job_t *job);
    bool (*done)(void *ctx, cart_err_t *out); /* true once for each begun */
} mod_wifi_port_t;

typedef struct {
    mod_wifi_port_t  port;
    cart_wifi_info_t told;
    uint32_t         app_gen; /* which asked */
    uint32_t         req_id;
    bool             busy, asked; /* the port is; somebody waits for it */
} mod_wifi_t;

void           mod_wifi_init(mod_wifi_t *d, const mod_wifi_port_t *port);
cart_service_t mod_wifi_service(mod_wifi_t *d);
bool           mod_wifi_connected(const mod_wifi_t *d); /* as of the last tick */
/* Answers, and tells the application in front about changes. */
void           mod_wifi_tick(mod_wifi_t *d, cart_host_t *host);

#endif /* CARTOS_MOD_WIFI_H */
