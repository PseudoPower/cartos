#ifndef CARTOS_MOD_TIMER_H
#define CARTOS_MOD_TIMER_H

#include "cart_host.h"
#include "cart_timer_v1.h"

#define MOD_TIMER_APP_BYTES 256u

typedef struct mod_timer mod_timer_t;

cart_err_t mod_timer_create(const cart_sys_hal_t *sys, mod_timer_t **out);
void mod_timer_destroy(mod_timer_t *t); /* after host shutdown */
cart_service_t mod_timer_service(mod_timer_t *t);
/* Main thread, after pump. Milliseconds until next tick, UINT32_MAX if
 * idle, zero if a newly posted event needs dispatch. */
uint32_t mod_timer_tick(mod_timer_t *t);

#endif
