#include "driver.h"
#include "mod_wifi.h"

static hl_env_t env;
static mod_wifi_t wifi;
static cart_wifi_info_t state = {.what = CART_WIFI_RESTING};
static mod_wifi_job_t job;
static uint32_t begun;
static bool over;
static cart_err_t answer = CART_OK;

static void look(void *ctx, cart_wifi_info_t *out)
{
    (void)ctx;
    *out = state;
}

static bool network(void *ctx, uint32_t index, cart_wifi_info_t *out)
{
    (void)ctx;
    if (index >= 2u) return false;
    *out = (cart_wifi_info_t){.what = CART_WIFI_LOCKED, .strength = (uint8_t)(3u - index), .name = "网络"};
    return true;
}

static cart_err_t begin(void *ctx, const mod_wifi_job_t *j)
{
    (void)ctx;
    job = *j;
    ++begun;
    over = false;
    return CART_OK;
}

static bool done(void *ctx, cart_err_t *out)
{
    (void)ctx;
    *out = answer;
    const bool now = over;
    over = false;
    return now;
}

static void finish(cart_err_t err)
{
    answer = err;
    over = true;
    mod_wifi_tick(&wifi, env.host);
}

static cart_err_t join(uint32_t slot, const char *name, const char *key)
{
    uint8_t buf[CART_WIFI_JOIN_MAX];
    cart_wr_t w = cart_wr_init(buf, sizeof(buf));
    cart_wifi_join_encode(&w, name, key);
    assert(!w.bad);
    return drv_start(slot, CART_WIFI_OP_JOIN, buf, w.len);
}

static void wire(void)
{
    uint8_t buf[CART_WIFI_JOIN_MAX + 1u];
    char name[CART_WIFI_NAME_MAX + 1u], key[CART_WIFI_KEY_MAX + 1u];
    static const uint8_t golden[] = {2u, 3u, 'a', 'b', 'x', 'y', 'z'};
    cart_wr_t w = cart_wr_init(buf, sizeof(buf));
    cart_wifi_join_encode(&w, "ab", "xyz");
    assert(!w.bad && w.len == sizeof(golden) && memcmp(buf, golden, w.len) == 0);
    for (size_t n = 0u; n <= sizeof(golden); ++n) assert(cart_wifi_join_decode(golden, n, name, key) == (n == sizeof(golden)));
    assert(strcmp(name, "ab") == 0 && strcmp(key, "xyz") == 0);
    static const uint8_t nul[] = {2u, 2u, 'a', 'b', 'x', 0u};
    assert(!cart_wifi_join_decode(nul, sizeof(nul), name, key));
    assert(!cart_wifi_name_ok("", 0u) && !cart_wifi_name_ok("a\n", 2u) && !cart_wifi_name_ok("\xC4\xE3", 2u) &&
           !cart_wifi_name_ok("123456789012345678901234567890123", 33u) && cart_wifi_name_ok("一二三四五六七八九十ab", 32u));
    w = cart_wr_init(buf, sizeof(buf));
    cart_wifi_join_encode(&w, "", "");
    assert(w.bad);
    w = cart_wr_init(buf, sizeof(buf));
    cart_wifi_forget_encode(&w, "ab");
    assert(w.len == 3u && cart_wifi_forget_decode(buf, 3u, name) && !cart_wifi_forget_decode(buf, 2u, name));
    const cart_wifi_info_t info = {.what = CART_WIFI_CONNECTED, .strength = 4u, .name = "ab"};
    cart_wifi_info_t back;
    w = cart_wr_init(buf, sizeof(buf));
    cart_wifi_info_encode(&w, &info);
    assert(w.len == 6u && cart_wifi_info_decode(buf, 6u, &back) && back.what == 3u && strcmp(back.name, "ab") == 0);
    buf[1] = 5u;
    assert(!cart_wifi_info_decode(buf, 6u, &back) && !cart_wifi_info_decode(buf, 5u, &back));
}

int main(void)
{
    wire();
    hl_init(&env, &drv_registry, "home", "home");
    hl_create(&env);
    mod_wifi_init(&wifi, &(mod_wifi_port_t){.look = look, .network = network, .begin = begin, .done = done});
    const cart_service_t svc = mod_wifi_service(&wifi);
    hl_register(&env, &svc, NULL);
    drv_begin(&env, CART_WIFI_SERVICE);
    hl_start(&env, "home");
    mod_wifi_tick(&wifi, env.host);
    assert(drv_events(CART_EV_SERVICE) == 0u);

    uint8_t buf[CART_WIFI_INFO_MAX], index[4] = {1u};
    size_t len = sizeof(buf);
    cart_wifi_info_t n;
    assert(drv_call(CART_WIFI_OP_LIST, index, 4u, buf, &len) == CART_OK && cart_wifi_info_decode(buf, len, &n) && n.strength == 2u);
    index[0] = 2u;
    len = sizeof(buf);
    assert(drv_call(CART_WIFI_OP_LIST, index, 4u, buf, &len) == CART_ERR_NOT_FOUND);
    len = 3u;
    assert(drv_call(CART_WIFI_OP_GET, NULL, 0u, buf, &len) == CART_ERR_OVERFLOW);
    assert(drv_call(CART_WIFI_OP_GET, index, 1u, buf, &len) == CART_ERR_INVALID);

    /* One at a time. */
    assert(drv_start(0u, CART_WIFI_OP_SCAN, NULL, 0u) == CART_OK && begun == 1u && job.op == CART_WIFI_OP_SCAN);
    assert(join(1u, "ab", "12345678") == CART_ERR_BUSY && begun == 1u);
    mod_wifi_tick(&wifi, env.host);
    assert(!drv_result(0u)->done);
    finish(CART_OK);
    assert(drv_result(0u)->done && drv_result(0u)->err == CART_OK);
    assert(join(1u, "ab", "12345678") == CART_OK && strcmp(job.name, "ab") == 0 && strcmp(job.key, "12345678") == 0);
    finish(CART_ERR_DENIED);
    assert(drv_result(1u)->done && drv_result(1u)->err == CART_ERR_DENIED);

    /* The application hears of changes, once each. */
    state = (cart_wifi_info_t){.what = CART_WIFI_CONNECTED, .strength = 3u, .name = "ab"};
    mod_wifi_tick(&wifi, env.host);
    hl_settle(&env);
    mod_wifi_tick(&wifi, env.host);
    hl_settle(&env);
    assert(drv_events(CART_EV_SERVICE) == 1u && cart_wifi_event_decode(drv_last(CART_EV_SERVICE), drv_last(CART_EV_SERVICE)->source_svc_id));

    /* An application that ends leaves the radio at it. */
    assert(drv_start(2u, CART_WIFI_OP_SCAN, NULL, 0u) == CART_OK);
    drv_launch("b");
    assert(drv_start(3u, CART_WIFI_OP_SCAN, NULL, 0u) == CART_ERR_BUSY);
    finish(CART_OK);
    assert(drv_start(3u, CART_WIFI_OP_SCAN, NULL, 0u) == CART_OK);
    finish(CART_OK);

    /* Off. */
    state = (cart_wifi_info_t){.what = CART_WIFI_OFF};
    assert(drv_start(4u, CART_WIFI_OP_SCAN, NULL, 0u) == CART_ERR_STALE && join(4u, "ab", "") == CART_ERR_STALE);
    const uint8_t on[4] = {1u}, two[4] = {2u};
    assert(drv_start(4u, CART_WIFI_OP_SWITCH, two, 4u) == CART_ERR_INVALID);
    assert(drv_start(4u, CART_WIFI_OP_SWITCH, on, 4u) == CART_OK && job.on);
    finish(CART_OK);
    cart_host_shutdown(env.host);
    hl_finish(&env);
    return 0;
}
