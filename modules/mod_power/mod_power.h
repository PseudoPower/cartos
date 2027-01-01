#ifndef CARTOS_MOD_POWER_H
#define CARTOS_MOD_POWER_H

/* power v1, and the rules all devices share: when the screen goes dark, when the
 * device sleeps and when the battery is low. The host reads the battery and carries
 * out what is due. Main thread only. The caller provides the memory. */
#include "cart_host.h"
#include "cart_power_v1.h"

#define MOD_POWER_LOOK_MS  2000u  /* at the battery */
#define MOD_POWER_LOW      10u    /* per cent: said once ... */
#define MOD_POWER_LOW_OVER 15u    /* ... until it was above this */
#define MOD_POWER_EMPTY_MS 30000u /* without a key, and an empty battery ends everything */

typedef struct {
    const cart_sys_hal_t *sys; /* copied */
    void *ctx;
    void (*read)(void *ctx, cart_power_state_t *out);
} mod_power_cfg_t;

typedef enum { MOD_POWER_NOTHING = 0, MOD_POWER_DARKEN, MOD_POWER_SLEEP } mod_power_due_t;

typedef struct {
    uint32_t screen_off_s, sleep_s; /* as in the settings, 0 = never */
    bool     busy;                  /* something goes on without keys, such as music */
} mod_power_rules_t;

typedef struct {
    cart_sys_hal_t     sys;
    void              *ctx;
    void             (*read)(void *ctx, cart_power_state_t *out);
    cart_power_state_t state;
    bool               looked, dark, low_told, low;
    uint32_t           awake_for; /* application generation, 0 = none */
    uint64_t           look_at, used_at, quiet_from; /* ms */
} mod_power_t;

void           mod_power_init(mod_power_t *p, const mod_power_cfg_t *cfg);
cart_service_t mod_power_service(mod_power_t *p);

void mod_power_used(mod_power_t *p); /* a key, or the device woke up */
void mod_power_dark(mod_power_t *p, bool dark); /* what the host did with the screen */
/* After pump. Milliseconds until it wants to run again. */
uint32_t mod_power_tick(mod_power_t *p, cart_host_t *host, const mod_power_rules_t *rules, mod_power_due_t *due);
/* True once each time the battery gets low. Ask while the screen can be seen. */
bool     mod_power_low(mod_power_t *p);
cart_power_state_t mod_power_state(const mod_power_t *p);

/* For next to the battery, NULL = nothing to add. */
const char *mod_power_note(const cart_power_state_t *s);
/* What is left in a lithium cell at rest with this voltage, roughly. */
uint32_t    mod_power_lithium(uint32_t millivolts);

#endif /* CARTOS_MOD_POWER_H */
