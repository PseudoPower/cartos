#ifndef CARTOS_PRETEND_WIFI_H
#define CARTOS_PRETEND_WIFI_H

/* A neighbourhood with four networks, for trying the settings without a radio:
 *   家里的网     with the key "a good key!", 咖啡馆 open, 楼上 with a weak signal, which
 *   never answers, and 办公室, which is kept and not near. Everything takes a second. */
#include "mod_wifi.h"

#define PRETEND_NETWORKS 4u

typedef struct {
    uint64_t       now, due; /* due: when the job is done, 0 = none */
    mod_wifi_job_t job;
    bool           off, scanned, kept[PRETEND_NETWORKS];
    uint32_t       in; /* the network connected to, from 1 */
} pretend_wifi_t;

void            pretend_wifi_init(pretend_wifi_t *p);
mod_wifi_port_t pretend_wifi_port(pretend_wifi_t *p);
/* Milliseconds until something happens by itself. */
uint32_t        pretend_wifi_wait(pretend_wifi_t *p, uint64_t now_us);

#endif /* CARTOS_PRETEND_WIFI_H */
