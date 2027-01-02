#include "pretend_wifi.h"

#define SECOND 1000000u

static const struct {
    const char *name, *key; /* "" = open, NULL = never answers */
    uint8_t     strength;
} around[PRETEND_NETWORKS] = {{"家里的网", "a good key!", 4u}, {"咖啡馆", "", 2u}, {"楼上", NULL, 1u}, {"办公室", "", 0u}};

void pretend_wifi_init(pretend_wifi_t *p) { *p = (pretend_wifi_t){.kept = {[3] = true}}; }

static void look(void *ctx, cart_wifi_info_t *out)
{
    const pretend_wifi_t *p = (const pretend_wifi_t *)ctx;
    *out = (cart_wifi_info_t){.what = p->off ? CART_WIFI_OFF : CART_WIFI_RESTING};
    if (p->due != 0u && p->job.op == CART_WIFI_OP_JOIN) out->what = CART_WIFI_CONNECTING;
    if (p->in == 0u) return;
    out->what = CART_WIFI_CONNECTED;
    out->strength = around[p->in - 1u].strength;
    strcpy(out->name, around[p->in - 1u].name);
}

static bool network(void *ctx, uint32_t index, cart_wifi_info_t *out)
{
    const pretend_wifi_t *p = (const pretend_wifi_t *)ctx;
    for (uint32_t i = 0u; i < PRETEND_NETWORKS; ++i) {
        if (!p->kept[i] && (!p->scanned || around[i].strength == 0u)) continue;
        if (index-- != 0u) continue;
        const bool open = around[i].key && around[i].key[0] == '\0';
        *out = (cart_wifi_info_t){
            .what = (uint8_t)((open ? 0u : CART_WIFI_LOCKED) | (p->kept[i] ? CART_WIFI_KEPT : 0u)),
            .strength = p->scanned ? around[i].strength : 0u
        };
        strcpy(out->name, around[i].name);
        return true;
    }
    return false;
}

static cart_err_t begin(void *ctx, const mod_wifi_job_t *job)
{
    pretend_wifi_t *p = (pretend_wifi_t *)ctx;
    p->job = *job;
    p->due = p->now + SECOND;
    if (job->op == CART_WIFI_OP_JOIN) p->in = 0u;
    return CART_OK;
}

static cart_err_t carry_out(pretend_wifi_t *p)
{
    const mod_wifi_job_t *j = &p->job;
    if (j->op == CART_WIFI_OP_SWITCH) {
        p->off = !j->on;
        if (p->off) p->in = 0u;
        return CART_OK;
    }
    if (j->op == CART_WIFI_OP_SCAN) {
        p->scanned = true;
        return CART_OK;
    }
    uint32_t i = 0u;
    while (i < PRETEND_NETWORKS && strcmp(around[i].name, j->name) != 0) ++i;
    if (i == PRETEND_NETWORKS) return CART_ERR_NOT_FOUND;
    if (j->op == CART_WIFI_OP_FORGET) {
        p->kept[i] = false;
        if (p->in == i + 1u) p->in = 0u;
        return CART_OK;
    }
    if (around[i].strength == 0u) return CART_ERR_NOT_FOUND;
    if (!around[i].key) return CART_ERR_IO;
    if (strcmp(around[i].key, j->key) != 0 && !(p->kept[i] && j->key[0] == '\0')) return CART_ERR_DENIED;
    p->kept[i] = true;
    p->in = i + 1u;
    return CART_OK;
}

static bool done(void *ctx, cart_err_t *out)
{
    pretend_wifi_t *p = (pretend_wifi_t *)ctx;
    if (p->due == 0u || p->now < p->due) return false;
    *out = carry_out(p);
    p->due = 0u;
    return true;
}

mod_wifi_port_t pretend_wifi_port(pretend_wifi_t *p)
{
    return (mod_wifi_port_t){.ctx = p, .look = look, .network = network, .begin = begin, .done = done};
}

uint32_t pretend_wifi_wait(pretend_wifi_t *p, uint64_t now_us)
{
    p->now = now_us;
    if (p->due == 0u) return UINT32_MAX;
    return now_us >= p->due ? 0u : (uint32_t)((p->due - now_us + 999u) / 1000u);
}
