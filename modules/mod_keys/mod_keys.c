#include "mod_keys.h"

#include <string.h>

#define NO_KEY  UINT32_MAX
#define NEVER   UINT64_MAX
#define VERSION 1u
#define HEAD    4u /* of what is kept: 'K', version, count:u16; a checksum:u32 at the end */
#define ENTRY   5u /* key:u16 press:u8 action:u8 length:u8, and the scene */

typedef struct {
    bool     down;
    bool     waits;     /* short or long is not decided yet */
    uint8_t  action[2];
    uint64_t since, due; /* due: the long press, or the next time; NEVER */
} press_t;

typedef struct {
    char     scene[CART_SCENE_ID_MAX];
    uint16_t key;
    uint8_t  press, action;
} chosen_t;

typedef struct {
    chosen_t entry[MOD_KEYS_CHOSEN];
    uint32_t count;
} table_t;

struct mod_keys {
    mod_keys_cfg_t cfg;
    cart_sys_hal_t sys;
    press_t        press[MOD_KEYS_MAX];
    uint32_t       last;   /* went down last: the only one that goes on */
    table_t       *chosen; /* of two, if it can be changed: as it is, and as it was */
};

static const struct {
    uint8_t     id;
    bool        offered; /* to choose from */
    const char *name;
} actions[] = {
    {CART_KEY_PREV, true, "上一页"}, {CART_KEY_NEXT, true, "下一页"}, {CART_KEY_BACK, true, "返回"},
    {CART_KEY_MENU, true, "菜单"}, {CART_ACTION_HOME, true, "回桌面"},
    {CART_ACTION_VOLUME_UP, true, "音量 +"}, {CART_ACTION_VOLUME_DOWN, true, "音量 -"},
    {CART_ACTION_LIGHT_UP, true, "前光 +"}, {CART_ACTION_LIGHT_DOWN, true, "前光 -"},
    {CART_ACTION_NONE, true, "无"},
    {CART_KEY_SELECT, false, "确定"}, {CART_KEY_UP, false, "上"}, {CART_KEY_DOWN, false, "下"},
    {CART_KEY_LEFT, false, "左"}, {CART_KEY_RIGHT, false, "右"}, {CART_ACTION_SCREEN, false, "关屏"},
    {CART_ACTION_SLEEP, false, "待机"}, {CART_ACTION_POWER_OFF, false, "关机"}
};
#define ACTIONS     (sizeof(actions) / sizeof(actions[0]))
#define SCENE_AFTER 4u /* in the list to choose from: behind those an application gets */

static void copy(char *to, size_t cap, const char *from)
{
    size_t n = 0u;
    while (n + 1u < cap && from[n] != '\0') ++n;
    memset(to, 0, cap);
    memcpy(to, from, n);
}

static bool is_scene(const char *s) { return s && s[0] != '\0'; }
static uint64_t now(const mod_keys_t *m) { return m->sys.now_us(m->sys.ctx); }

static bool goes_on(uint32_t action)
{
    return (action >= CART_KEY_UP && action <= CART_KEY_RIGHT) ||
           (action >= CART_ACTION_VOLUME_UP && action <= CART_ACTION_LIGHT_DOWN);
}

/* ---- Scenes ---- */

static const cart_scene_t *declared(const mod_keys_t *m, uint32_t index)
{
    return m->cfg.scenes.nth ? m->cfg.scenes.nth(m->cfg.scenes.ctx, index) : NULL;
}

/* The first that is called like that, from index on. */
static const cart_scene_t *scene_from(const mod_keys_t *m, const char *id, uint32_t *index)
{
    const cart_scene_t *s;
    for (; (s = declared(m, *index)) != NULL; ++*index) {
        if (strcmp(s->id, id) == 0) return s;
    }
    return NULL;
}

/* Of all there are, each one once. NULL behind the last. */
static const cart_scene_t *nth_scene(const mod_keys_t *m, uint32_t nth)
{
    const cart_scene_t *s;
    for (uint32_t i = 0u; (s = declared(m, i)) != NULL; ++i) {
        uint32_t first = 0u;
        if (scene_from(m, s->id, &first) == s && nth-- == 0u) return s;
    }
    return NULL;
}

/* Whoever names the scene may name what can be done in it. nth counts each number once. */
static const cart_scene_action_t *scene_action(const mod_keys_t *m, const char *scene, uint32_t id, uint32_t nth)
{
    uint32_t seen[2] = {0u, 0u};
    const cart_scene_t *s;
    for (uint32_t i = 0u; is_scene(scene) && (s = scene_from(m, scene, &i)) != NULL; ++i) {
        for (uint32_t k = 0u; k < s->count && k < CART_SCENE_ACTIONS; ++k) {
            const uint32_t bit = (uint32_t)s->action[k].id - CART_ACTION_SCENE_FIRST;
            if (bit > CART_ACTION_SCENE_LAST - CART_ACTION_SCENE_FIRST || (seen[bit / 32u] >> bit % 32u & 1u) != 0u) continue;
            seen[bit / 32u] |= 1u << bit % 32u;
            if (id != 0u ? s->action[k].id == id : nth-- == 0u) return &s->action[k];
        }
    }
    return NULL;
}

/* ---- What a press means ---- */

static uint32_t index_of(const mod_keys_t *m, uint16_t key)
{
    const mod_keys_device_t *v = m->cfg.device;
    for (uint32_t i = 0u; i < v->count; ++i) {
        if (v->key[i].id == key && (m->cfg.missing >> i & 1u) == 0u) return i;
    }
    return NO_KEY;
}

static bool is_offered(const mod_keys_t *m, uint32_t i)
{
    const bool light = actions[i].id == CART_ACTION_LIGHT_UP || actions[i].id == CART_ACTION_LIGHT_DOWN;
    return actions[i].offered && (!light || m->cfg.light);
}

static const char *name_of(const mod_keys_t *m, const char *scene, uint32_t action)
{
    for (uint32_t i = 0u; i < ACTIONS; ++i) {
        if (actions[i].id == action) return actions[i].name;
    }
    const cart_scene_action_t *a = scene_action(m, scene, action, 0u);
    return a ? a->name : "";
}

/* An application may be gone that gave a number its meaning. */
static bool can_choose(const mod_keys_t *m, const char *scene, uint32_t action)
{
    for (uint32_t i = 0u; i < ACTIONS; ++i) {
        if (actions[i].id == action) return is_offered(m, i);
    }
    return scene_action(m, scene, action, 0u) != NULL;
}

static chosen_t *find(const mod_keys_t *m, const char *scene, uint16_t key, uint32_t press)
{
    for (uint32_t i = 0u; m->chosen && i < m->chosen->count; ++i) {
        chosen_t *c = &m->chosen->entry[i];
        if (c->key == key && c->press == press && strcmp(c->scene, scene) == 0) return c;
    }
    return NULL;
}

static uint32_t chosen_for(const mod_keys_t *m, const char *scene, uint16_t key, uint32_t press)
{
    const chosen_t *c = find(m, scene, key, press);
    return c && can_choose(m, scene, c->action) ? c->action : CART_ACTION_UNSET;
}

static uint32_t meaning(const mod_keys_t *m, const char *scene, uint32_t i, uint32_t press)
{
    const mod_keys_device_t *v = m->cfg.device;
    const mod_keys_key_t *k = &v->key[i];
    uint32_t a = CART_ACTION_UNSET;
    if ((k->flags & CART_KEYS_FIXED) != 0u) return k->action[press];
    if (press == CART_KEYS_LONG && (k->flags & CART_KEYS_HOLDS) == 0u) return CART_ACTION_NONE;
    if (is_scene(scene)) a = chosen_for(m, scene, k->id, press);
    if (a == CART_ACTION_UNSET) a = chosen_for(m, "", k->id, press);
    for (uint32_t s = 0u; a == CART_ACTION_UNSET && is_scene(scene) && s < v->scenes; ++s) {
        if (v->scene[s].key == k->id && strcmp(v->scene[s].scene, scene) == 0) a = v->scene[s].action[press];
    }
    return a == CART_ACTION_UNSET ? k->action[press] : a;
}

uint32_t mod_keys_action(mod_keys_t *m, const char *scene, uint16_t key, cart_keys_press_t press)
{
    const uint32_t i = index_of(m, key);
    return i == NO_KEY ? CART_ACTION_NONE : meaning(m, scene, i, press);
}

/* ---- Presses ---- */

void mod_keys_cancel(mod_keys_t *m)
{
    for (uint32_t i = 0u; i < MOD_KEYS_MAX; ++i) m->press[i] = (press_t){.due = NEVER};
    m->last = NO_KEY;
}

static uint64_t hold_us(const mod_keys_t *m)
{
    return (m->cfg.device->hold_ms != 0u ? m->cfg.device->hold_ms : MOD_KEYS_HOLD_MS) * (uint64_t)1000u;
}

static uint64_t repeat_us(const mod_keys_t *m)
{
    return (m->cfg.device->repeat_ms != 0u ? m->cfg.device->repeat_ms : MOD_KEYS_REPEAT_MS) * (uint64_t)1000u;
}

static void act(const mod_keys_t *m, uint32_t action) { m->cfg.act(m->cfg.ctx, action); }
static void felt(const mod_keys_t *m, bool counts) { if (counts && m->cfg.felt) m->cfg.felt(m->cfg.ctx); }

/* What is held now means this, and in a while it may again. */
static void hold(mod_keys_t *m, uint32_t i)
{
    press_t *p = &m->press[i];
    const uint32_t action = p->action[CART_KEYS_LONG];
    felt(m, p->waits && action != CART_ACTION_NONE);
    p->waits = false;
    p->due = goes_on(action) && m->last == i ? now(m) + repeat_us(m) : NEVER;
    if (action != CART_ACTION_NONE) act(m, action); /* may cancel */
}

void mod_keys_down(mod_keys_t *m, uint16_t key, uint64_t at_us)
{
    const uint32_t i = index_of(m, key);
    for (uint32_t k = 0u; k < MOD_KEYS_MAX; ++k) { /* one that goes on stops for another */
        if (!m->press[k].waits) m->press[k].due = NEVER;
    }
    m->last = i;
    if (i == NO_KEY) {
        act(m, CART_ACTION_NONE);
        return;
    }
    const char *scene = m->cfg.scene ? m->cfg.scene(m->cfg.ctx) : NULL;
    const bool taken = (m->cfg.device->key[i].flags & CART_KEYS_TAKEN) != 0u;
    press_t *p = &m->press[i];
    *p = (press_t){.down = true, .since = at_us != 0u ? at_us : now(m), .due = NEVER};
    for (uint32_t n = 0u; n < 2u; ++n) p->action[n] = (uint8_t)meaning(m, scene, i, n);
    const uint8_t first = p->action[CART_KEYS_SHORT], then = p->action[CART_KEYS_LONG];
    const bool same = first == then && goes_on(first);
    p->waits = taken || (then != CART_ACTION_NONE && !same);
    if (p->waits || same) p->due = p->since + hold_us(m);
    felt(m, first != CART_ACTION_NONE || then != CART_ACTION_NONE);
    if (!p->waits) act(m, first);
}

void mod_keys_long(mod_keys_t *m, uint16_t key)
{
    const uint32_t i = index_of(m, key);
    if (i != NO_KEY && m->press[i].down && m->press[i].waits) hold(m, i);
}

void mod_keys_up(mod_keys_t *m, uint16_t key, uint64_t at_us)
{
    const uint32_t i = index_of(m, key);
    if (i == NO_KEY || !m->press[i].down) return;
    press_t *p = &m->press[i];
    const bool waited = p->waits, held = at_us != 0u && at_us >= p->since + hold_us(m);
    if (waited && held) hold(m, i);
    const uint32_t action = p->action[CART_KEYS_SHORT];
    *p = (press_t){.due = NEVER};
    if (waited && !held) act(m, action);
}

void mod_keys_tap(mod_keys_t *m, uint16_t key)
{
    act(m, mod_keys_action(m, m->cfg.scene ? m->cfg.scene(m->cfg.ctx) : NULL, key, CART_KEYS_SHORT));
}

uint32_t mod_keys_tick(mod_keys_t *m)
{
    for (uint32_t i = 0u; i < MOD_KEYS_MAX; ++i) {
        if (m->press[i].due <= now(m)) hold(m, i);
    }
    uint64_t next = NEVER;
    for (uint32_t i = 0u; i < MOD_KEYS_MAX; ++i) {
        if (m->press[i].due < next) next = m->press[i].due;
    }
    const uint64_t t = now(m);
    return next == NEVER ? UINT32_MAX : next <= t ? 0u : (uint32_t)((next - t + 999u) / 1000u);
}

/* ---- What was chosen ---- */

static uint32_t checksum(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0u; i < n; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}

static void save(mod_keys_t *m)
{
    if (!m->cfg.save) return;
    uint8_t *buf = (uint8_t *)m->sys.alloc_fn(m->sys.ctx, MOD_KEYS_BYTES);
    if (!buf) return; /* holds until the power goes */
    cart_wr_t w = cart_wr_init(buf, MOD_KEYS_BYTES);
    cart_wr_u8(&w, 'K');
    cart_wr_u8(&w, VERSION);
    cart_wr_u16(&w, (uint16_t)m->chosen->count);
    for (uint32_t i = 0u; i < m->chosen->count; ++i) {
        const chosen_t *c = &m->chosen->entry[i];
        const size_t n = strlen(c->scene);
        cart_wr_u16(&w, c->key);
        cart_wr_u8(&w, c->press);
        cart_wr_u8(&w, c->action);
        cart_wr_u8(&w, (uint8_t)n);
        cart_wr_bytes(&w, c->scene, n);
    }
    cart_wr_u32(&w, checksum(buf, w.len));
    if (!w.bad) m->cfg.save(m->cfg.ctx, buf, w.len);
    m->sys.free_fn(m->sys.ctx, buf);
}

/* Entries for keys there are not are left out; anything else that is wrong spoils all. */
static bool decode(mod_keys_t *m, const uint8_t *buf, size_t len)
{
    if (len < HEAD + 4u) return false;
    cart_rd_t tail = cart_rd_init(buf + len - 4u, 4u), r = cart_rd_init(buf, len - 4u);
    if (cart_rd_u32(&tail) != checksum(buf, len - 4u)) return false;
    if (cart_rd_u8(&r) != 'K' || cart_rd_u8(&r) != VERSION) return false;
    const uint32_t count = cart_rd_u16(&r);
    if (count > MOD_KEYS_CHOSEN) return false;
    for (uint32_t i = 0u; i < count; ++i) {
        chosen_t c = {{0}, 0u, 0u, 0u};
        c.key = cart_rd_u16(&r);
        c.press = cart_rd_u8(&r);
        c.action = cart_rd_u8(&r);
        const size_t n = cart_rd_u8(&r);
        if (n >= sizeof(c.scene)) return false;
        cart_rd_bytes(&r, c.scene, n);
        if (r.bad || c.press > CART_KEYS_LONG || !cart_utf8_valid((const uint8_t *)c.scene, n)) return false;
        const uint32_t k = index_of(m, c.key);
        if (k == NO_KEY || (m->cfg.device->key[k].flags & CART_KEYS_FIXED) != 0u || find(m, c.scene, c.key, c.press)) continue;
        m->chosen->entry[m->chosen->count++] = c;
    }
    return cart_rd_done(&r);
}

static bool has(const mod_keys_t *m, const char *scene, uint32_t action)
{
    for (uint32_t i = 0u; i < m->cfg.device->count; ++i) {
        if ((m->cfg.missing >> i & 1u) != 0u) continue;
        if (meaning(m, scene, i, CART_KEYS_SHORT) == action || meaning(m, scene, i, CART_KEYS_LONG) == action) return true;
    }
    return false;
}

static bool scene_ok(const mod_keys_t *m, const char *id, const char *name, cart_keys_answer_t *out)
{
    const bool back = has(m, id, CART_KEY_BACK);
    if (back && has(m, id, CART_ACTION_HOME)) return true;
    out->result = back ? CART_KEYS_NO_HOME : CART_KEYS_NO_BACK;
    copy(out->scene, sizeof(out->scene), name);
    return false;
}

/* A way back and a way to the desktop, wherever the person may be. */
static bool all_ok(const mod_keys_t *m, cart_keys_answer_t *out)
{
    const mod_keys_device_t *v = m->cfg.device;
    *out = (cart_keys_answer_t){.result = CART_KEYS_DONE};
    if (!scene_ok(m, "", "通用", out)) return false;
    const cart_scene_t *s;
    for (uint32_t i = 0u; (s = nth_scene(m, i)) != NULL; ++i) {
        if (!scene_ok(m, s->id, s->name, out)) return false;
    }
    /* Of applications that are not here now. */
    for (uint32_t i = 0u; i < v->scenes; ++i) {
        if (!scene_ok(m, v->scene[i].scene, v->scene[i].scene, out)) return false;
    }
    for (uint32_t i = 0u; i < m->chosen->count; ++i) {
        const char *id = m->chosen->entry[i].scene;
        if (!scene_ok(m, id, id, out)) return false;
    }
    return true;
}

static cart_err_t settle(mod_keys_t *m, cart_keys_answer_t *out)
{
    if (!all_ok(m, out)) {
        m->chosen[0] = m->chosen[1];
        return CART_OK;
    }
    mod_keys_cancel(m); /* whatever is held was something else a moment ago */
    save(m);
    return CART_OK;
}

static bool knows(const mod_keys_t *m, const char *scene)
{
    uint32_t i = 0u;
    return !is_scene(scene) || scene_from(m, scene, &i) != NULL;
}

cart_err_t mod_keys_set(mod_keys_t *m, const char *scene, uint16_t key, cart_keys_press_t press, uint32_t action,
                        cart_keys_answer_t *out)
{
    if (!m->chosen) return CART_ERR_DENIED;
    if (!scene || strlen(scene) >= CART_SCENE_ID_MAX) return CART_ERR_INVALID;
    const uint32_t i = index_of(m, key);
    if (i == NO_KEY || !knows(m, scene)) return CART_ERR_NOT_FOUND;
    const mod_keys_key_t *k = &m->cfg.device->key[i];
    if ((k->flags & CART_KEYS_FIXED) != 0u || (press == CART_KEYS_LONG && (k->flags & CART_KEYS_HOLDS) == 0u)) {
        return CART_ERR_DENIED;
    }
    if (action != CART_ACTION_UNSET && !can_choose(m, scene, action)) return CART_ERR_NOT_FOUND;
    /* Back to the board's own, so that what it has for scenes counts again. */
    if (!is_scene(scene) && action == k->action[press]) action = CART_ACTION_UNSET;
    m->chosen[1] = m->chosen[0];
    chosen_t *c = find(m, scene, key, press);
    if (action == CART_ACTION_UNSET) {
        if (c) *c = m->chosen->entry[--m->chosen->count];
    } else {
        if (!c && m->chosen->count == MOD_KEYS_CHOSEN) return CART_ERR_QUOTA;
        if (!c) c = &m->chosen->entry[m->chosen->count++];
        *c = (chosen_t){.key = key, .press = (uint8_t)press, .action = (uint8_t)action};
        copy(c->scene, sizeof(c->scene), scene);
    }
    return settle(m, out);
}

cart_err_t mod_keys_reset(mod_keys_t *m, cart_keys_answer_t *out)
{
    if (!m->chosen) return CART_ERR_DENIED;
    m->chosen[1] = m->chosen[0];
    m->chosen->count = 0u;
    return settle(m, out);
}

/* ---- keys v1 ---- */

static cart_err_t tell_scene(const mod_keys_t *m, uint32_t index, cart_wr_t *w)
{
    cart_keys_scene_t s = {{0}, {0}};
    const cart_scene_t *d = index != 0u ? nth_scene(m, index - 1u) : NULL;
    if (index != 0u && !d) return CART_ERR_NOT_FOUND;
    if (d) copy(s.id, sizeof(s.id), d->id);
    copy(s.name, sizeof(s.name), d ? d->name : "通用");
    cart_keys_scene_encode(w, &s);
    return CART_OK;
}

static cart_err_t tell_key(const mod_keys_t *m, uint32_t index, const char *scene, cart_wr_t *w)
{
    for (uint32_t i = 0u; i < m->cfg.device->count; ++i) {
        if ((m->cfg.missing >> i & 1u) != 0u || index-- != 0u) continue;
        const mod_keys_key_t *k = &m->cfg.device->key[i];
        cart_keys_key_t out = {.id = k->id, .place = k->place, .flags = k->flags};
        copy(out.name, sizeof(out.name), k->name ? k->name : "");
        for (uint32_t n = 0u; n < 2u; ++n) {
            out.action[n] = (uint8_t)meaning(m, scene, i, n);
            out.chosen[n] = (uint8_t)chosen_for(m, scene, k->id, n);
            copy(out.does[n], sizeof(out.does[n]), name_of(m, scene, out.action[n]));
        }
        cart_keys_key_encode(w, &out);
        return CART_OK;
    }
    return CART_ERR_NOT_FOUND;
}

/* In a scene: nothing of its own, what applications get, what the scene adds, the system. */
static cart_err_t tell_action(const mod_keys_t *m, uint32_t index, const char *scene, cart_wr_t *w)
{
    if (is_scene(scene) && index-- == 0u) {
        cart_keys_named_encode(w, CART_ACTION_UNSET, "不单独设置");
        return CART_OK;
    }
    uint32_t added = 0u;
    while (scene_action(m, scene, 0u, added)) ++added;
    if (index >= SCENE_AFTER && index - SCENE_AFTER < added) {
        const cart_scene_action_t *a = scene_action(m, scene, 0u, index - SCENE_AFTER);
        cart_keys_named_encode(w, a->id, a->name);
        return CART_OK;
    }
    if (index >= SCENE_AFTER) index -= added;
    for (uint32_t i = 0u; i < ACTIONS; ++i) {
        if (!is_offered(m, i) || index-- != 0u) continue;
        cart_keys_named_encode(w, actions[i].id, actions[i].name);
        return CART_OK;
    }
    return CART_ERR_NOT_FOUND;
}

static cart_err_t change(mod_keys_t *m, uint16_t op, const uint8_t *req, size_t len, cart_wr_t *w)
{
    char scene[CART_SCENE_ID_MAX] = {0};
    uint16_t key = 0u;
    uint8_t press = 0u, action = 0u;
    cart_keys_answer_t out = {0u, {0}};
    if (w->cap < CART_KEYS_ANSWER_SIZE) return CART_ERR_OVERFLOW; /* before anything is changed */
    if (op == CART_KEYS_OP_RESET ? len != 0u : !cart_keys_set_decode(req, len, scene, &key, &press, &action)) {
        return CART_ERR_INVALID;
    }
    const cart_err_t err = op == CART_KEYS_OP_RESET ? mod_keys_reset(m, &out)
                         : mod_keys_set(m, scene, key, (cart_keys_press_t)press, action, &out);
    if (err == CART_OK) cart_keys_named_encode(w, out.result, out.scene);
    return err;
}

static cart_err_t call_sync(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                            const uint8_t *req, size_t len, uint8_t *resp, size_t *resp_len)
{
    (void)host;
    (void)account;
    mod_keys_t *m = (mod_keys_t *)ctx;
    if (!resp || !resp_len) return CART_ERR_INVALID;
    cart_wr_t w = cart_wr_init(resp, *resp_len);
    char scene[CART_SCENE_ID_MAX] = {0};
    uint32_t index = 0u;
    cart_err_t err = CART_ERR_INVALID;
    if (op == CART_KEYS_OP_SET || op == CART_KEYS_OP_RESET) {
        err = change(m, op, req, len, &w);
    } else if (op == CART_KEYS_OP_SCENE) {
        cart_rd_t r = cart_rd_init(req, len);
        index = cart_rd_u32(&r);
        if (cart_rd_done(&r)) err = tell_scene(m, index, &w);
    } else if ((op == CART_KEYS_OP_KEY || op == CART_KEYS_OP_ACTION) && cart_keys_ask_decode(req, len, &index, scene)) {
        err = !knows(m, scene) ? CART_ERR_NOT_FOUND
            : op == CART_KEYS_OP_KEY ? tell_key(m, index, scene, &w) : tell_action(m, index, scene, &w);
    }
    if (err != CART_OK) return err;
    if (w.bad) return CART_ERR_OVERFLOW;
    *resp_len = w.len;
    return CART_OK;
}

cart_service_t mod_keys_service(mod_keys_t *m)
{
    return (cart_service_t){.name = CART_KEYS_SERVICE, .version = CART_KEYS_VERSION, .ctx = m, .call_sync = call_sync};
}

/* ---- Life ---- */

static void load(mod_keys_t *m)
{
    if (!m->cfg.load) return;
    uint8_t *buf = (uint8_t *)m->sys.alloc_fn(m->sys.ctx, MOD_KEYS_BYTES);
    if (!buf) return;
    const size_t len = m->cfg.load(m->cfg.ctx, buf, MOD_KEYS_BYTES);
    cart_keys_answer_t out;
    if (len > MOD_KEYS_BYTES || !decode(m, buf, len) || !all_ok(m, &out)) m->chosen->count = 0u;
    m->sys.free_fn(m->sys.ctx, buf);
}

cart_err_t mod_keys_create(const mod_keys_cfg_t *cfg, mod_keys_t **out)
{
    if (!cfg || !cfg->sys || !cfg->sys->now_us || !cfg->act || !cfg->device || !cfg->device->key ||
        cfg->device->count > MOD_KEYS_MAX || !out) {
        return CART_ERR_INVALID;
    }
    const cart_sys_hal_t *sys = cfg->sys;
    mod_keys_t *m = (mod_keys_t *)sys->alloc_fn(sys->ctx, sizeof(*m));
    if (!m) return CART_ERR_NOMEM;
    memset(m, 0, sizeof(*m));
    m->cfg = *cfg;
    m->sys = *sys;
    mod_keys_cancel(m);
    if (cfg->changeable) {
        m->chosen = (table_t *)sys->alloc_fn(sys->ctx, 2u * sizeof(table_t));
        if (!m->chosen) {
            sys->free_fn(sys->ctx, m);
            return CART_ERR_NOMEM;
        }
        m->chosen->count = 0u;
        load(m);
    }
    *out = m;
    return CART_OK;
}

void mod_keys_destroy(mod_keys_t *m)
{
    if (!m) return;
    if (m->chosen) m->sys.free_fn(m->sys.ctx, m->chosen);
    m->sys.free_fn(m->sys.ctx, m);
}
