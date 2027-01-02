#undef NDEBUG
#include "cardputer_keys.h"
#include "mod_keys.h"
#include "paper_keys.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define MS 1000ull

static uint64_t   now = 1000000u;
static int        live, refuse;
static uint32_t   done[32], count;
static const char *front;
static bool       cancels;
static uint8_t    kept[MOD_KEYS_BYTES];
static size_t     kept_len;
static uint32_t   saves, feels;
static mod_keys_t *m;

static void *take(void *ctx, size_t n) { (void)ctx; if (refuse != 0 && --refuse == 0) return NULL; ++live; return malloc(n); }
static void give(void *ctx, void *p) { (void)ctx; if (p) --live; free(p); }
static uint64_t clock_us(void *ctx) { (void)ctx; return now; }
static const char *scene(void *ctx) { (void)ctx; return front; }
static size_t load(void *ctx, uint8_t *buf, size_t cap) { (void)ctx; assert(kept_len <= cap); memcpy(buf, kept, kept_len); return kept_len; }
static void save(void *ctx, const uint8_t *buf, size_t len) { (void)ctx; ++saves; memcpy(kept, buf, len); kept_len = len; }
static void felt(void *ctx) { (void)ctx; ++feels; }
static void act(void *ctx, uint32_t a)
{
    (void)ctx;
    assert(count < 32u);
    done[count++] = a;
    if (cancels) mod_keys_cancel(m);
}

static const cart_scene_t scenes[] = {
    {"reading", "阅读", 2u, {{64u, "目录"}, {66u, "书签"}}},
    {"reading", "看书", 2u, {{64u, "章节"}, {67u, "刷新屏幕"}}}, /* of another application */
    {"playing", "播放", 1u, {{70u, "歌词"}}}
};
static uint32_t declared = 3u;
static const cart_scene_t *nth(void *ctx, uint32_t i) { (void)ctx; return i < declared ? &scenes[i] : NULL; }

static const cart_sys_hal_t sys = {.alloc_fn = take, .free_fn = give, .now_us = clock_us};

static void start(const mod_keys_device_t *device, uint32_t missing, bool changeable)
{
    const mod_keys_cfg_t cfg = {
        .sys = &sys, .device = device, .missing = missing, .changeable = changeable, .light = true,
        .scenes = {NULL, nth}, .scene = scene, .act = act, .felt = felt, .load = load, .save = save
    };
    front = NULL;
    count = 0u;
    assert(mod_keys_create(&cfg, &m) == CART_OK);
}

static void stop(void)
{
    mod_keys_destroy(m);
    m = NULL;
    assert(live == 0);
}

/* What was done since the last time is this, 0 ends it. */
static bool did(uint32_t a, uint32_t b, uint32_t c)
{
    const uint32_t want[] = {a, b, c, 0u};
    uint32_t n = 0u;
    while (want[n] != 0u) ++n;
    const bool ok = n == count && memcmp(done, want, n * sizeof(done[0])) == 0;
    count = 0u;
    return ok;
}

static void wait_ms(uint32_t ms)
{
    for (uint32_t i = 0u; i < ms; i += 10u) {
        now += 10u * MS;
        (void)mod_keys_tick(m);
    }
}

static void press(uint16_t key, uint32_t ms)
{
    mod_keys_down(m, key, 0u);
    wait_ms(ms);
    mod_keys_up(m, key, 0u);
}

static void test_presses(void)
{
    start(&paper_keys, 0u, false);
    /* With a long press of its own it is decided when the key is let go. */
    mod_keys_down(m, PAPER_KEY_COVER_HOME, 0u);
    wait_ms(300u);
    assert(did(0u, 0u, 0u));
    mod_keys_up(m, PAPER_KEY_COVER_HOME, 0u);
    assert(did(CART_KEY_BACK, 0u, 0u));
    mod_keys_down(m, PAPER_KEY_COVER_HOME, 0u);
    assert(mod_keys_tick(m) == MOD_KEYS_HOLD_MS);
    wait_ms(600u);
    assert(did(CART_ACTION_HOME, 0u, 0u) && mod_keys_tick(m) == UINT32_MAX);
    wait_ms(5000u); /* once */
    mod_keys_up(m, PAPER_KEY_COVER_HOME, 0u);
    assert(did(0u, 0u, 0u));
    /* Without, at once. */
    mod_keys_down(m, PAPER_KEY_COVER_PREV, 0u);
    assert(did(CART_KEY_PREV, 0u, 0u) && mod_keys_tick(m) == UINT32_MAX);
    wait_ms(2000u);
    mod_keys_up(m, PAPER_KEY_COVER_PREV, 0u);
    assert(did(0u, 0u, 0u));
    /* The long press belongs to the device. */
    press(PAPER_KEY_BOOT, 100u);
    assert(did(CART_ACTION_HOME, 0u, 0u));
    press(PAPER_KEY_BOOT, 5000u);
    assert(did(0u, 0u, 0u));
    /* Volume at once, and on. */
    press(PAPER_KEY_VOLUME_UP, 30u);
    assert(did(CART_ACTION_VOLUME_UP, 0u, 0u));
    press(PAPER_KEY_VOLUME_DOWN, 750u);
    assert(did(CART_ACTION_VOLUME_DOWN, CART_ACTION_VOLUME_DOWN, CART_ACTION_VOLUME_DOWN));
    front = "reading";
    press(PAPER_KEY_VOLUME_UP, 100u);
    assert(did(CART_KEY_PREV, 0u, 0u));
    press(PAPER_KEY_VOLUME_DOWN, 750u);
    assert(did(CART_ACTION_VOLUME_DOWN, CART_ACTION_VOLUME_DOWN, 0u));

    /* What a key means is settled when it goes down. */
    mod_keys_down(m, PAPER_KEY_VOLUME_UP, 0u);
    front = "";
    mod_keys_up(m, PAPER_KEY_VOLUME_UP, 0u);
    assert(did(CART_KEY_PREV, 0u, 0u));

    /* Heard of late: how long it took decides, if the board knows. */
    now += 3000u * MS;
    mod_keys_down(m, PAPER_KEY_COVER_HOME, now - 2000u * MS);
    mod_keys_up(m, PAPER_KEY_COVER_HOME, now - 1900u * MS);
    assert(did(CART_KEY_BACK, 0u, 0u));
    mod_keys_down(m, PAPER_KEY_COVER_HOME, now - 2000u * MS);
    mod_keys_up(m, PAPER_KEY_COVER_HOME, now - 1000u * MS);
    assert(did(CART_ACTION_HOME, 0u, 0u));
    /* Or it has recognised the long press itself, a moment before. */
    mod_keys_down(m, PAPER_KEY_COVER_HOME, 0u);
    mod_keys_long(m, PAPER_KEY_COVER_HOME);
    mod_keys_long(m, PAPER_KEY_COVER_HOME);
    wait_ms(1000u);
    mod_keys_up(m, PAPER_KEY_COVER_HOME, 0u);
    assert(did(CART_ACTION_HOME, 0u, 0u));

    /* Half of a press is none. */
    mod_keys_up(m, PAPER_KEY_COVER_HOME, 0u);
    mod_keys_down(m, PAPER_KEY_COVER_HOME, 0u);
    mod_keys_cancel(m);
    wait_ms(1000u);
    mod_keys_up(m, PAPER_KEY_COVER_HOME, 0u);
    assert(did(0u, 0u, 0u) && mod_keys_tick(m) == UINT32_MAX);

    /* Two at a time; cancelled from within; and one nobody knows. */
    mod_keys_down(m, PAPER_KEY_COVER_HOME, 0u);
    mod_keys_down(m, PAPER_KEY_VOLUME_UP, 0u);
    mod_keys_up(m, PAPER_KEY_COVER_HOME, 0u);
    mod_keys_up(m, PAPER_KEY_VOLUME_UP, 0u);
    assert(did(CART_ACTION_VOLUME_UP, CART_KEY_BACK, 0u));
    cancels = true;
    press(PAPER_KEY_VOLUME_UP, 3000u);
    press(PAPER_KEY_COVER_HOME, 3000u);
    cancels = false;
    assert(did(CART_ACTION_VOLUME_UP, CART_ACTION_HOME, 0u));
    mod_keys_down(m, 99u, 0u);
    assert(count == 1u && done[0] == CART_ACTION_NONE);
    count = 0u;
    stop();
    /* A key this model has not got. */
    start(&paper_keys, paper_keys_missing(PAPER_KEYS_470), false);
    assert(mod_keys_action(m, "", PAPER_KEY_HOME, CART_KEYS_SHORT) == CART_ACTION_NONE &&
           mod_keys_action(m, "", PAPER_KEY_COVER_HOME, CART_KEYS_LONG) == CART_ACTION_HOME);
    stop();
}

/* So often, with the key down for so long. */
static uint32_t feel(uint16_t key, uint32_t ms)
{
    feels = 0u;
    press(key, ms);
    count = 0u;
    return feels;
}

static void test_felt(void)
{
    kept_len = 0u;
    start(&paper_keys, paper_keys_missing(PAPER_KEYS_470), true);
    /* At once, however it ends; and again when it has become a long press. */
    feels = 0u;
    mod_keys_down(m, PAPER_KEY_COVER_HOME, 0u);
    assert(feels == 1u && count == 0u);
    wait_ms(400u);
    mod_keys_up(m, PAPER_KEY_COVER_HOME, 0u);
    assert(feels == 1u && did(CART_KEY_BACK, 0u, 0u));
    assert(feel(PAPER_KEY_COVER_HOME, 3000u) == 2u);
    assert(feel(PAPER_KEY_COVER_PREV, 3000u) == 1u && feel(PAPER_KEY_BOOT, 3000u) == 1u);
    /* What goes on is felt where it begins only. */
    assert(feel(PAPER_KEY_VOLUME_UP, 50u) == 1u && feel(PAPER_KEY_VOLUME_UP, 2000u) == 1u);
    front = "reading";
    assert(feel(PAPER_KEY_VOLUME_UP, 50u) == 1u && feel(PAPER_KEY_VOLUME_UP, 2000u) == 2u);
    front = NULL;
    /* The board noticed the long press itself, or all of it is heard of late. */
    feels = 0u;
    mod_keys_down(m, PAPER_KEY_COVER_HOME, 0u);
    mod_keys_long(m, PAPER_KEY_COVER_HOME);
    mod_keys_up(m, PAPER_KEY_COVER_HOME, 0u);
    assert(feels == 2u);
    now += 3000u * MS;
    mod_keys_down(m, PAPER_KEY_COVER_HOME, now - 2000u * MS);
    mod_keys_up(m, PAPER_KEY_COVER_HOME, now - 1000u * MS);
    assert(feels == 4u);
    /* Not for a key that does nothing, is not there, or only comes up. */
    cart_keys_answer_t out;
    assert(mod_keys_set(m, "", PAPER_KEY_COVER_PREV, CART_KEYS_SHORT, CART_ACTION_NONE, &out) == CART_OK);
    assert(feel(PAPER_KEY_COVER_PREV, 3000u) == 0u && feel(99u, 50u) == 0u);
    mod_keys_up(m, PAPER_KEY_COVER_HOME, 0u);
    mod_keys_down(m, PAPER_KEY_COVER_HOME, 0u);
    mod_keys_cancel(m);
    wait_ms(1000u);
    assert(feels == 1u);
    count = 0u;
    stop();
}

static cart_keys_answer_t set(const char *where, uint16_t key, cart_keys_press_t p, uint32_t action)
{
    cart_keys_answer_t out = {9u, {0}};
    assert(mod_keys_set(m, where, key, p, action, &out) == CART_OK);
    return out;
}

static uint32_t means(const char *where, uint16_t key, cart_keys_press_t p) { return mod_keys_action(m, where, key, p); }

static void test_order(void)
{
    kept_len = 0u;
    saves = 0u;
    start(&paper_keys, paper_keys_missing(PAPER_KEYS_470), true);
    const uint16_t up = PAPER_KEY_VOLUME_UP;
    assert(means("", up, CART_KEYS_SHORT) == CART_ACTION_VOLUME_UP && means("reading", up, CART_KEYS_SHORT) == CART_KEY_PREV);
    /* What a person chose for everything counts more than the board's own for a scene. */
    assert(set("", up, CART_KEYS_SHORT, CART_KEY_MENU).result == CART_KEYS_DONE);
    assert(means("", up, CART_KEYS_SHORT) == CART_KEY_MENU && means("reading", up, CART_KEYS_SHORT) == CART_KEY_MENU &&
           means("reading", up, CART_KEYS_LONG) == CART_ACTION_VOLUME_UP);
    assert(set("reading", up, CART_KEYS_SHORT, 66u).result == CART_KEYS_DONE);
    assert(means("", up, CART_KEYS_SHORT) == CART_KEY_MENU && means("reading", up, CART_KEYS_SHORT) == 66u &&
           means("playing", up, CART_KEYS_SHORT) == CART_KEY_MENU);
    front = "reading";
    press(up, 50u);
    assert(did(66u, 0u, 0u) && saves == 2u);
    /* NONE is a choice too, UNSET is none. */
    assert(set("reading", up, CART_KEYS_SHORT, CART_ACTION_NONE).result == CART_KEYS_DONE);
    assert(means("reading", up, CART_KEYS_SHORT) == CART_ACTION_NONE);
    assert(set("reading", up, CART_KEYS_SHORT, CART_ACTION_UNSET).result == CART_KEYS_DONE);
    assert(means("reading", up, CART_KEYS_SHORT) == CART_KEY_MENU);
    /* The board's own again, and with it that of the scene. */
    assert(set("", up, CART_KEYS_SHORT, CART_ACTION_VOLUME_UP).result == CART_KEYS_DONE);
    assert(means("reading", up, CART_KEYS_SHORT) == CART_KEY_PREV);

    cart_keys_answer_t out;
    assert(mod_keys_set(m, "", PAPER_KEY_POWER, CART_KEYS_SHORT, CART_KEY_BACK, &out) == CART_ERR_DENIED);
    assert(mod_keys_set(m, "", PAPER_KEY_BOOT, CART_KEYS_LONG, CART_KEY_BACK, &out) == CART_ERR_DENIED);
    assert(mod_keys_set(m, "", PAPER_KEY_HOME, CART_KEYS_SHORT, CART_KEY_BACK, &out) == CART_ERR_NOT_FOUND);
    assert(mod_keys_set(m, "", up, CART_KEYS_SHORT, 66u, &out) == CART_ERR_NOT_FOUND); /* of a scene only */
    assert(mod_keys_set(m, "playing", up, CART_KEYS_SHORT, 66u, &out) == CART_ERR_NOT_FOUND);
    assert(mod_keys_set(m, "", up, CART_KEYS_SHORT, CART_ACTION_POWER_OFF, &out) == CART_ERR_NOT_FOUND);
    assert(mod_keys_set(m, "nowhere", up, CART_KEYS_SHORT, CART_KEY_BACK, &out) == CART_ERR_NOT_FOUND);
    stop();
    start(&paper_keys, 0u, false);
    assert(mod_keys_set(m, "", up, CART_KEYS_SHORT, CART_KEY_BACK, &out) == CART_ERR_DENIED &&
           mod_keys_reset(m, &out) == CART_ERR_DENIED);
    stop();
}

static void test_guard(void)
{
    kept_len = 0u;
    start(&paper_keys, paper_keys_missing(PAPER_KEYS_470), true);
    const uint16_t middle = PAPER_KEY_COVER_HOME;
    saves = 0u;
    cart_keys_answer_t a = set("", middle, CART_KEYS_SHORT, CART_KEY_MENU);
    assert(a.result == CART_KEYS_NO_BACK && strcmp(a.scene, "通用") == 0 && saves == 0u);
    assert(means("", middle, CART_KEYS_SHORT) == CART_KEY_BACK);
    /* BOOT is another way to the desktop, until that changes too. */
    assert(set("reading", middle, CART_KEYS_LONG, 64u).result == CART_KEYS_DONE);
    a = set("", PAPER_KEY_BOOT, CART_KEYS_SHORT, CART_KEY_MENU);
    assert(a.result == CART_KEYS_NO_HOME && strcmp(a.scene, "阅读") == 0);
    assert(means("", PAPER_KEY_BOOT, CART_KEYS_SHORT) == CART_ACTION_HOME && means("reading", middle, CART_KEYS_LONG) == 64u);
    a = set("playing", middle, CART_KEYS_SHORT, CART_ACTION_NONE);
    assert(a.result == CART_KEYS_NO_BACK && strcmp(a.scene, "播放") == 0);
    /* With another key for it, it may go. */
    assert(set("", PAPER_KEY_COVER_PREV, CART_KEYS_LONG, CART_KEY_BACK).result == CART_KEYS_DONE);
    assert(set("playing", middle, CART_KEYS_SHORT, CART_ACTION_NONE).result == CART_KEYS_DONE);
    a = set("", PAPER_KEY_COVER_PREV, CART_KEYS_LONG, CART_ACTION_NONE);
    assert(a.result == CART_KEYS_NO_BACK && strcmp(a.scene, "播放") == 0);
    cart_keys_answer_t out;
    assert(mod_keys_reset(m, &out) == CART_OK && out.result == CART_KEYS_DONE);
    assert(means("playing", middle, CART_KEYS_SHORT) == CART_KEY_BACK && kept_len == 8u);
    stop();
}

static void test_kept(void)
{
    kept_len = 0u;
    start(&paper_keys, paper_keys_missing(PAPER_KEYS_470), true);
    assert(set("reading", PAPER_KEY_COVER_PREV, CART_KEYS_LONG, 64u).result == CART_KEYS_DONE);
    assert(set("", PAPER_KEY_COVER_NEXT, CART_KEYS_LONG, CART_ACTION_LIGHT_UP).result == CART_KEYS_DONE);
    stop();
    start(&paper_keys, paper_keys_missing(PAPER_KEYS_470), true);
    assert(means("reading", PAPER_KEY_COVER_PREV, CART_KEYS_LONG) == 64u &&
           means("", PAPER_KEY_COVER_NEXT, CART_KEYS_LONG) == CART_ACTION_LIGHT_UP);
    /* Without the application its action means nothing, and is there again with it. */
    declared = 0u;
    assert(means("reading", PAPER_KEY_COVER_PREV, CART_KEYS_LONG) == CART_ACTION_NONE);
    declared = 3u;
    assert(means("reading", PAPER_KEY_COVER_PREV, CART_KEYS_LONG) == 64u);
    stop();

    static uint8_t good[MOD_KEYS_BYTES];
    const size_t len = kept_len;
    memcpy(good, kept, len);
    for (size_t i = 0u; i < len; ++i) { /* any bit, or any end, and everything is as at first */
        memcpy(kept, good, len);
        kept[i] ^= 0x10u;
        kept_len = len;
        start(&paper_keys, paper_keys_missing(PAPER_KEYS_470), true);
        assert(means("", PAPER_KEY_COVER_NEXT, CART_KEYS_LONG) == CART_ACTION_NONE);
        stop();
        memcpy(kept, good, len);
        kept_len = i;
        start(&paper_keys, paper_keys_missing(PAPER_KEYS_470), true);
        assert(means("", PAPER_KEY_COVER_NEXT, CART_KEYS_LONG) == CART_ACTION_NONE);
        stop();
    }
    /* Kept by another model: a key this one has not got is left out, the rest counts. */
    memcpy(kept, good, len);
    kept_len = len;
    start(&paper_keys, paper_keys_missing(PAPER_KEYS_470 & ~(1u << PAPER_KEY_COVER_PREV)), true);
    assert(means("", PAPER_KEY_COVER_NEXT, CART_KEYS_LONG) == CART_ACTION_LIGHT_UP);
    stop();
    kept_len = 0u;
    for (int i = 1; i < 4; ++i) { /* no memory */
        const mod_keys_cfg_t cfg = {.sys = &sys, .device = &paper_keys, .changeable = true, .act = act, .load = load};
        refuse = i;
        const cart_err_t err = mod_keys_create(&cfg, &m);
        assert(err == (i < 3 ? CART_ERR_NOMEM : CART_OK));
        refuse = 0;
        if (err == CART_OK) mod_keys_destroy(m);
        assert(live == 0);
    }
}

static cart_err_t call(uint16_t op, const cart_wr_t *w, uint8_t *resp, size_t *len)
{
    const cart_service_t s = mod_keys_service(m);
    return s.call_sync(s.ctx, NULL, (cart_mem_account_t){0}, op, w ? w->buf : NULL, w ? w->len : 0u, resp, len);
}

static bool listed(uint32_t index, const char *where, uint8_t *id, char name[CART_SCENE_NAME_MAX])
{
    uint8_t req[CART_KEYS_ASK_SIZE], resp[CART_KEYS_ACTION_SIZE];
    size_t len = sizeof(resp);
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_keys_ask_encode(&w, index, where);
    return call(CART_KEYS_OP_ACTION, &w, resp, &len) == CART_OK && cart_keys_named_decode(resp, len, id, name);
}

static void test_service(void)
{
    kept_len = 0u;
    start(&paper_keys, paper_keys_missing(PAPER_KEYS_470), true);
    uint8_t req[32], resp[128], id;
    char name[CART_SCENE_NAME_MAX];
    static const char *const names[] = {"通用", "阅读", "播放"};
    for (uint32_t i = 0u; i < 4u; ++i) {
        cart_keys_scene_t s;
        cart_wr_t w = cart_wr_init(req, sizeof(req));
        cart_wr_u32(&w, i);
        size_t len = sizeof(resp);
        const cart_err_t err = call(CART_KEYS_OP_SCENE, &w, resp, &len);
        assert(i == 3u ? err == CART_ERR_NOT_FOUND : err == CART_OK && cart_keys_scene_decode(resp, len, &s) &&
               strcmp(s.name, names[i]) == 0 && (s.id[0] == '\0') == (i == 0u));
    }
    /* Each action once, those of the scene in the middle. */
    static const uint8_t reading[] = {255u, 4u, 5u, 1u, 2u, 64u, 66u, 67u, 128u, 129u, 130u, 131u, 132u, 0u};
    for (uint32_t i = 0u; i < sizeof(reading); ++i) assert(listed(i, "reading", &id, name) && id == reading[i] && name[0] != '\0');
    assert(!listed(sizeof(reading), "reading", &id, name) && !listed(0u, "nowhere", &id, name));
    for (uint32_t i = 1u; i < 5u; ++i) assert(listed(i - 1u, "", &id, name) && id == reading[i]);
    assert(listed(4u, "", &id, name) && id == CART_ACTION_HOME && listed(9u, "", &id, name) && !listed(10u, "", &id, name));

    assert(set("reading", PAPER_KEY_COVER_HOME, CART_KEYS_LONG, 64u).result == CART_KEYS_DONE);
    cart_keys_key_t k;
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_keys_ask_encode(&w, 1u, "reading");
    size_t len = sizeof(resp);
    assert(call(CART_KEYS_OP_KEY, &w, resp, &len) == CART_OK && len == CART_KEYS_KEY_SIZE &&
           cart_keys_key_decode(resp, len, &k) && k.id == PAPER_KEY_COVER_HOME && k.place == CART_KEYS_BELOW &&
           k.action[0] == CART_KEY_BACK && k.chosen[0] == CART_ACTION_UNSET && k.action[1] == 64u && k.chosen[1] == 64u &&
           strcmp(k.does[0], "返回") == 0 && strcmp(k.does[1], "目录") == 0);
    w = cart_wr_init(req, sizeof(req));
    cart_keys_ask_encode(&w, 7u, "");
    len = sizeof(resp);
    assert(call(CART_KEYS_OP_KEY, &w, resp, &len) == CART_ERR_NOT_FOUND); /* seven keys in all */
    /* No room for the answer: nothing is changed. */
    w = cart_wr_init(req, sizeof(req));
    cart_keys_set_encode(&w, "", PAPER_KEY_COVER_PREV, CART_KEYS_SHORT, CART_KEY_MENU);
    len = 3u;
    assert(call(CART_KEYS_OP_SET, &w, resp, &len) == CART_ERR_OVERFLOW && means("", PAPER_KEY_COVER_PREV, CART_KEYS_SHORT) == CART_KEY_PREV);
    len = sizeof(resp);
    assert(call(CART_KEYS_OP_SET, &w, resp, &len) == CART_OK && cart_keys_named_decode(resp, len, &id, name) && id == CART_KEYS_DONE);
    assert(means("", PAPER_KEY_COVER_PREV, CART_KEYS_SHORT) == CART_KEY_MENU);
    --w.len;
    len = sizeof(resp);
    assert(call(CART_KEYS_OP_SET, &w, resp, &len) == CART_ERR_INVALID && call(9u, NULL, resp, &len) == CART_ERR_INVALID);
    assert(call(CART_KEYS_OP_RESET, NULL, resp, &len) == CART_OK && means("", PAPER_KEY_COVER_PREV, CART_KEYS_SHORT) == CART_KEY_PREV);
    stop();
}

/* As it was before there were tables. */
static void test_cardputer(void)
{
    static const struct { uint16_t key; uint32_t action, dark; bool repeats; } want[] = {
        {'3', CART_ACTION_SOFT, CART_ACTION_SOFT, false}, {'4', CART_ACTION_SOFT + 1, CART_KEY_PREV, false},
        {'5', CART_ACTION_SOFT + 2, CART_KEY_MENU, false}, {'6', CART_ACTION_SOFT + 3, CART_KEY_NEXT, false},
        {'7', CART_ACTION_SOFT + 4, CART_ACTION_SOFT + 4, false},
        {';', CART_KEY_UP, CART_KEY_UP, true}, {'.', CART_KEY_DOWN, CART_KEY_DOWN, true},
        {',', CART_KEY_LEFT, CART_KEY_LEFT, true}, {'/', CART_KEY_RIGHT, CART_KEY_RIGHT, true},
        {'\n', CART_KEY_SELECT, CART_KEY_SELECT, false}, {'`', CART_KEY_BACK, CART_KEY_BACK, false},
        {'\b', CART_KEY_BACK, CART_KEY_BACK, false}, {' ', CART_KEY_MENU, CART_KEY_MENU, false},
        {'\t', CART_KEY_MENU, CART_KEY_MENU, false}, {'[', CART_KEY_PREV, CART_KEY_PREV, false},
        {']', CART_KEY_NEXT, CART_KEY_NEXT, false},
        {'-', CART_ACTION_VOLUME_DOWN, CART_ACTION_VOLUME_DOWN, true}, {'=', CART_ACTION_VOLUME_UP, CART_ACTION_VOLUME_UP, true},
        {'-' | CARDPUTER_FN, CART_ACTION_LIGHT_DOWN, CART_ACTION_LIGHT_DOWN, true},
        {'=' | CARDPUTER_FN, CART_ACTION_LIGHT_UP, CART_ACTION_LIGHT_UP, true},
        {CARDPUTER_G0, CART_ACTION_SCREEN, CART_ACTION_SCREEN, false}, {'h', CART_ACTION_HOME, CART_ACTION_HOME, false}
    };
    const uint32_t n = sizeof(want) / sizeof(want[0]);
    start(&cardputer_keys, 0u, false);
    assert(cardputer_keys.count == n);
    for (uint32_t i = 0u; i < n; ++i) {
        front = NULL;
        mod_keys_down(m, want[i].key, 0u);
        assert(count == 1u && done[0] == want[i].action); /* at once */
        wait_ms(390u);
        assert(count == 1u);
        wait_ms(10u + 2u * 120u); /* after 400 ms, then every 120 */
        mod_keys_up(m, want[i].key, 0u);
        assert(count == (want[i].repeats ? 4u : 1u) && done[count - 1u] == want[i].action);
        wait_ms(1000u);
        assert(count == (want[i].repeats ? 4u : 1u));
        count = 0u;
        front = CARDPUTER_DARK;
        press(want[i].key, 20u);
        assert(did(want[i].dark, 0u, 0u));
    }
    /* Any other key ends it, also one without a meaning. */
    front = NULL;
    mod_keys_down(m, ';', 0u);
    mod_keys_down(m, 'q', 0u);
    wait_ms(1000u);
    assert(count == 2u && done[0] == CART_KEY_UP && done[1] == CART_ACTION_NONE);
    count = 0u;
    mod_keys_down(m, ';', 0u);
    mod_keys_down(m, '.', 0u);
    mod_keys_up(m, ';', 0u); /* the later one goes on */
    wait_ms(400u);
    assert(did(CART_KEY_UP, CART_KEY_DOWN, CART_KEY_DOWN));
    stop();
}

int main(void)
{
    (void)sizeof(char[CART_ACTION_SCENE_FIRST == 64 && CART_ACTION_HOME == 128 && CART_ACTION_POWER_OFF == 135 ? 1 : -1]);
    test_presses();
    test_felt();
    test_order();
    test_guard();
    test_kept();
    test_service();
    test_cardputer();
    return 0;
}
