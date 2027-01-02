#include "driver.h"
#include "mod_disk.h"

static hl_env_t env;
static mod_disk_t disk;
static cart_disk_state_t state = CART_DISK_OURS;
static cart_err_t answer = CART_OK;
static uint32_t lent, taken;

static cart_disk_state_t look(void *ctx)
{
    (void)ctx;
    return state;
}

static cart_err_t lend(void *ctx)
{
    (void)ctx;
    ++lent;
    if (answer == CART_OK) state = CART_DISK_WAITING;
    return answer;
}

static void take_back(void *ctx)
{
    (void)ctx;
    ++taken;
    state = CART_DISK_OURS;
}

static cart_err_t ask(uint32_t slot) { return drv_start(slot, CART_DISK_OP_LEND, NULL, 0u); }

int main(void)
{
    hl_init(&env, &drv_registry, "home", "home");
    hl_create(&env);
    mod_disk_init(&disk, &(mod_disk_port_t){.state = look, .lend = lend, .take_back = take_back});
    const cart_service_t svc = mod_disk_service(&disk);
    hl_register(&env, &svc, NULL);
    drv_begin(&env, CART_DISK_SERVICE);
    hl_start(&env, "home");

    /* Nothing slow within the call of the application, which would be ended for it. */
    (void)mod_disk_tick(&disk, env.host);
    assert(ask(0u) == CART_OK && lent == 0u && !drv_result(0u)->done && ask(1u) == CART_ERR_BUSY);
    assert(mod_disk_tick(&disk, env.host) == 0u && lent == 1u && mod_disk_is_lent(&disk));
    assert(drv_result(0u)->done && drv_result(0u)->err == CART_OK);
    assert(mod_disk_tick(&disk, env.host) == MOD_DISK_LOOK_MS && ask(1u) == CART_ERR_BUSY);
    assert(drv_call(CART_DISK_OP_TAKE_BACK, NULL, 0u, NULL, NULL) == CART_OK && taken == 0u && mod_disk_is_lent(&disk));
    (void)mod_disk_tick(&disk, env.host);
    assert(taken == 1u && !mod_disk_is_lent(&disk) && mod_disk_tick(&disk, env.host) == UINT32_MAX);

    answer = CART_ERR_IO; /* it stays here */
    assert(ask(0u) == CART_OK);
    (void)mod_disk_tick(&disk, env.host);
    assert(drv_result(0u)->done && drv_result(0u)->err == CART_ERR_IO && !mod_disk_is_lent(&disk));
    answer = CART_OK;
    state = CART_DISK_NO_CARD;
    assert(ask(0u) == CART_ERR_NOT_FOUND);
    state = CART_DISK_OURS;

    assert(ask(0u) == CART_OK); /* and the application ends first */
    drv_launch("b");
    (void)mod_disk_tick(&disk, env.host);
    assert(lent == 2u && taken == 1u);
    assert(ask(0u) == CART_OK); /* and then */
    (void)mod_disk_tick(&disk, env.host);
    assert(lent == 3u && mod_disk_is_lent(&disk));
    drv_launch("home");
    (void)mod_disk_tick(&disk, env.host);
    assert(taken == 2u && !mod_disk_is_lent(&disk));
    cart_host_shutdown(env.host);
    hl_finish(&env);
    return 0;
}
