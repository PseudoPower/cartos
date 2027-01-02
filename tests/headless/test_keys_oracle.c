#undef NDEBUG
#include "cart_keys_oracle.h"
#include "mod_keys.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DECL_SCENES 8u
#define MAX_BOARD_SCENES 64u
#define SCENE_PROBE_MAX 5u

static uint64_t s_now = 1000000u;
static int s_live;

static uint8_t s_kept[MOD_KEYS_BYTES];
static size_t s_kept_len;

static uint8_t s_saved[MOD_KEYS_BYTES];
static size_t s_saved_len;
static uint32_t s_saves;

static mod_keys_key_t s_keys[MOD_KEYS_MAX];
static mod_keys_scene_t s_board_scenes[MAX_BOARD_SCENES];
static mod_keys_device_t s_dev;

static cart_scene_t s_scenes[MAX_DECL_SCENES];
static uint32_t s_scene_count;

static uint32_t s_before_act[SCENE_PROBE_MAX][MOD_KEYS_MAX][2];
static uint8_t s_before_chosen[SCENE_PROBE_MAX][MOD_KEYS_MAX][2];

static void *alloc_cb(void *ctx, size_t n)
{
    (void)ctx;
    ++s_live;
    return malloc(n);
}

static void free_cb(void *ctx, void *p)
{
    (void)ctx;
    if (p) --s_live;
    free(p);
}

static uint64_t clock_cb(void *ctx)
{
    (void)ctx;
    return s_now;
}

static const cart_scene_t *nth_scene_cb(void *ctx, uint32_t i)
{
    (void)ctx;
    return i < s_scene_count ? &s_scenes[i] : NULL;
}

static const char *cur_scene_cb(void *ctx)
{
    (void)ctx;
    return "";
}

static void act_cb(void *ctx, uint32_t action)
{
    (void)ctx;
    (void)action;
}

static size_t load_cb(void *ctx, uint8_t *buf, size_t cap)
{
    (void)ctx;
    assert(s_kept_len <= cap);
    if (s_kept_len > 0u) memcpy(buf, s_kept, s_kept_len);
    return s_kept_len;
}

static void save_cb(void *ctx, const uint8_t *buf, size_t len)
{
    (void)ctx;
    assert(len <= sizeof(s_saved));
    ++s_saves;
    if (len > 0u) memcpy(s_saved, buf, len);
    s_saved_len = len;
}

static const cart_sys_hal_t s_sys = {
    .alloc_fn = alloc_cb,
    .free_fn = free_cb,
    .now_us = clock_cb,
};

static const char *scene_id_to_str(uint64_t id)
{
    switch (id) {
    case 0ULL: return "";
    case 1ULL: return "reading";
    case 2ULL: return "playing";
    case 3ULL: return "orphan";
    case 4ULL: return "unknown";
    default:
        assert(false && "unexpected scene id");
        return "";
    }
}

static const char *scene_name_to_str(uint64_t id)
{
    switch (id) {
    case 0ULL: return "通用";
    case 1ULL: return "阅读";
    case 2ULL: return "播放";
    case 3ULL: return "orphan";
    case 4ULL: return "unknown";
    default:
        assert(false && "unexpected scene id");
        return "";
    }
}

static uint64_t answer_name_to_scene_id(const char *name)
{
    if (strcmp(name, "") == 0 || strcmp(name, "通用") == 0) return 0ULL;
    if (strcmp(name, "reading") == 0 || strcmp(name, "阅读") == 0) return 1ULL;
    if (strcmp(name, "playing") == 0 || strcmp(name, "播放") == 0) return 2ULL;
    if (strcmp(name, "orphan") == 0) return 3ULL;
    if (strcmp(name, "unknown") == 0) return 4ULL;
    assert(false && "unexpected answer scene name");
    return UINT64_MAX;
}

static void copy_cstr(char *dst, size_t cap, const char *src)
{
    const size_t n = strlen(src);
    assert(n < cap);
    memset(dst, 0, cap);
    memcpy(dst, src, n);
}

static uint32_t fnv1a_checksum(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0u; i < n; ++i) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}

static cart_keys_press_t map_press(const cart_keys_vch_Press_t *p)
{
    return p->tag == CART_KEYS_VCH_PRESS_SHORT ? CART_KEYS_SHORT : CART_KEYS_LONG;
}

static cart_keys_vch_KeysErr_t map_err(cart_err_t err)
{
    switch (err) {
    case CART_OK: return (cart_keys_vch_KeysErr_t){.tag = CART_KEYS_VCH_KEYSERR_OK};
    case CART_ERR_DENIED: return (cart_keys_vch_KeysErr_t){.tag = CART_KEYS_VCH_KEYSERR_DENIED};
    case CART_ERR_NOT_FOUND: return (cart_keys_vch_KeysErr_t){.tag = CART_KEYS_VCH_KEYSERR_NOTFOUND};
    case CART_ERR_QUOTA: return (cart_keys_vch_KeysErr_t){.tag = CART_KEYS_VCH_KEYSERR_QUOTA};
    default:
        assert(false && "unexpected cart_err_t");
        return (cart_keys_vch_KeysErr_t){.tag = CART_KEYS_VCH_KEYSERR_DENIED};
    }
}

static cart_keys_vch_KeysAnswer_t map_answer(cart_err_t err, const cart_keys_answer_t *ans)
{
    if (err != CART_OK) {
        return (cart_keys_vch_KeysAnswer_t){
            .tag = CART_KEYS_VCH_KEYSANSWER_DONE,
            .data = {.NoBack = 0ULL},
        };
    }
    switch (ans->result) {
    case CART_KEYS_DONE:
        return (cart_keys_vch_KeysAnswer_t){
            .tag = CART_KEYS_VCH_KEYSANSWER_DONE,
            .data = {.NoBack = 0ULL},
        };
    case CART_KEYS_NO_BACK:
        return (cart_keys_vch_KeysAnswer_t){
            .tag = CART_KEYS_VCH_KEYSANSWER_NOBACK,
            .data = {.NoBack = answer_name_to_scene_id(ans->scene)},
        };
    case CART_KEYS_NO_HOME:
        return (cart_keys_vch_KeysAnswer_t){
            .tag = CART_KEYS_VCH_KEYSANSWER_NOHOME,
            .data = {.NoHome = answer_name_to_scene_id(ans->scene)},
        };
    default:
        assert(false && "unexpected cart_keys_result_t");
        return (cart_keys_vch_KeysAnswer_t){
            .tag = CART_KEYS_VCH_KEYSANSWER_DONE,
            .data = {.NoBack = 0ULL},
        };
    }
}

static void encode_initial_chosen(const cart_keys_vch_slice_ChosenEntry_t *chosen)
{
    s_kept_len = 0u;
    if (chosen->len == 0u) return;
    assert(chosen->len <= MOD_KEYS_CHOSEN);
    cart_wr_t w = cart_wr_init(s_kept, sizeof(s_kept));
    cart_wr_u8(&w, (uint8_t)'K');
    cart_wr_u8(&w, 1u);
    cart_wr_u16(&w, (uint16_t)chosen->len);
    for (size_t i = 0u; i < chosen->len; ++i) {
        const cart_keys_vch_ChosenEntry_t *ce = &chosen->data[i];
        const char *sc = scene_id_to_str(ce->scene);
        const size_t slen = strlen(sc);
        assert(slen < CART_SCENE_ID_MAX);
        cart_wr_u16(&w, (uint16_t)ce->key);
        cart_wr_u8(&w, (uint8_t)map_press(&ce->press));
        cart_wr_u8(&w, (uint8_t)ce->action);
        cart_wr_u8(&w, (uint8_t)slen);
        cart_wr_bytes(&w, sc, slen);
    }
    cart_wr_u32(&w, fnv1a_checksum(s_kept, w.len));
    assert(!w.bad);
    s_kept_len = w.len;
}

static uint32_t build_device_and_scenes(const cart_keys_vch_DeviceConfig_t *cfg)
{
    uint32_t missing_mask = 0u;
    assert(cfg->keys.len <= MOD_KEYS_MAX);
    assert(cfg->board_scenes.len <= MAX_BOARD_SCENES);
    assert(cfg->declared_scenes.len <= MAX_DECL_SCENES);

    memset(&s_dev, 0, sizeof(s_dev));
    for (size_t i = 0u; i < cfg->keys.len; ++i) {
        const cart_keys_vch_KeyDef_t *kd = &cfg->keys.data[i];
        s_keys[i] = (mod_keys_key_t){
            .id = (uint16_t)kd->id,
            .name = "key",
            .place = CART_KEYS_BELOW,
            .flags = (uint8_t)((kd->holds ? CART_KEYS_HOLDS : 0u) | (kd->fixed ? CART_KEYS_FIXED : 0u)),
            .action = {(uint8_t)kd->short_act, (uint8_t)kd->long_act},
        };
        if (kd->missing) missing_mask |= 1u << (uint32_t)i;
    }

    for (size_t i = 0u; i < cfg->board_scenes.len; ++i) {
        const cart_keys_vch_BoardSceneDef_t *bs = &cfg->board_scenes.data[i];
        s_board_scenes[i] = (mod_keys_scene_t){
            .scene = scene_id_to_str(bs->scene),
            .key = (uint16_t)bs->key,
            .action = {(uint8_t)bs->short_act, (uint8_t)bs->long_act},
        };
    }

    s_dev.key = s_keys;
    s_dev.count = (uint8_t)cfg->keys.len;
    s_dev.scene = cfg->board_scenes.len > 0u ? s_board_scenes : NULL;
    s_dev.scenes = (uint8_t)cfg->board_scenes.len;

    s_scene_count = (uint32_t)cfg->declared_scenes.len;
    for (size_t i = 0u; i < cfg->declared_scenes.len; ++i) {
        const uint64_t sid = cfg->declared_scenes.data[i];
        cart_scene_t *sc = &s_scenes[i];
        memset(sc, 0, sizeof(*sc));
        copy_cstr(sc->id, sizeof(sc->id), scene_id_to_str(sid));
        copy_cstr(sc->name, sizeof(sc->name), scene_name_to_str(sid));
        for (size_t j = 0u; j < cfg->scene_actions.len; ++j) {
            const cart_keys_vch_SceneActionDef_t *sa = &cfg->scene_actions.data[j];
            if (sa->scene == sid) {
                assert(sc->count < CART_SCENE_ACTIONS);
                sc->action[sc->count].id = (uint8_t)sa->action;
                copy_cstr(sc->action[sc->count].name, sizeof(sc->action[sc->count].name), "act");
                ++sc->count;
            }
        }
    }
    return missing_mask;
}

static bool query_op_key(mod_keys_t *m, uint32_t present_idx, const char *scene, cart_keys_key_t *out)
{
    uint8_t req[CART_KEYS_ASK_SIZE];
    uint8_t resp[CART_KEYS_KEY_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_keys_ask_encode(&w, present_idx, scene);
    assert(!w.bad);
    size_t resp_len = sizeof(resp);
    const cart_service_t svc = mod_keys_service(m);
    const cart_err_t err = svc.call_sync(svc.ctx, NULL, (cart_mem_account_t){0},
                                         CART_KEYS_OP_KEY, req, w.len, resp, &resp_len);
    if (err != CART_OK) return false;
    assert(cart_keys_key_decode(resp, resp_len, out));
    return true;
}

static bool scene_known_in_cfg(const cart_keys_vch_DeviceConfig_t *cfg, uint64_t sid)
{
    if (sid == 0ULL) return true;
    for (size_t i = 0u; i < cfg->declared_scenes.len; ++i) {
        if (cfg->declared_scenes.data[i] == sid) return true;
    }
    return false;
}

static void snapshot_observables(mod_keys_t *m, const cart_keys_vch_DeviceConfig_t *cfg)
{
    for (uint64_t s = 0ULL; s < SCENE_PROBE_MAX; ++s) {
        const char *sc = scene_id_to_str(s);
        uint32_t present_idx = 0u;
        for (size_t k = 0u; k < cfg->keys.len; ++k) {
            const uint16_t kid = (uint16_t)cfg->keys.data[k].id;
            s_before_act[s][k][0] = mod_keys_action(m, sc, kid, CART_KEYS_SHORT);
            s_before_act[s][k][1] = mod_keys_action(m, sc, kid, CART_KEYS_LONG);
            s_before_chosen[s][k][0] = CART_ACTION_UNSET;
            s_before_chosen[s][k][1] = CART_ACTION_UNSET;
            if (!cfg->keys.data[k].missing && scene_known_in_cfg(cfg, s)) {
                cart_keys_key_t kinfo;
                assert(query_op_key(m, present_idx, sc, &kinfo));
                s_before_chosen[s][k][0] = kinfo.chosen[0];
                s_before_chosen[s][k][1] = kinfo.chosen[1];
                ++present_idx;
            }
        }
    }
}

static bool observables_unchanged(mod_keys_t *m, const cart_keys_vch_DeviceConfig_t *cfg)
{
    for (uint64_t s = 0ULL; s < SCENE_PROBE_MAX; ++s) {
        const char *sc = scene_id_to_str(s);
        uint32_t present_idx = 0u;
        for (size_t k = 0u; k < cfg->keys.len; ++k) {
            const uint16_t kid = (uint16_t)cfg->keys.data[k].id;
            if (mod_keys_action(m, sc, kid, CART_KEYS_SHORT) != s_before_act[s][k][0]) return false;
            if (mod_keys_action(m, sc, kid, CART_KEYS_LONG) != s_before_act[s][k][1]) return false;
            if (!cfg->keys.data[k].missing && scene_known_in_cfg(cfg, s)) {
                cart_keys_key_t kinfo;
                if (!query_op_key(m, present_idx, sc, &kinfo)) return false;
                if (kinfo.chosen[0] != s_before_chosen[s][k][0]) return false;
                if (kinfo.chosen[1] != s_before_chosen[s][k][1]) return false;
                ++present_idx;
            }
        }
    }
    return true;
}

static bool scene_has_back_and_home(mod_keys_t *m, const cart_keys_vch_DeviceConfig_t *cfg, const char *scene)
{
    bool has_back = false;
    bool has_home = false;
    for (size_t k = 0u; k < cfg->keys.len; ++k) {
        if (cfg->keys.data[k].missing) continue;
        const uint16_t kid = (uint16_t)cfg->keys.data[k].id;
        const uint32_t s_act = mod_keys_action(m, scene, kid, CART_KEYS_SHORT);
        const uint32_t l_act = mod_keys_action(m, scene, kid, CART_KEYS_LONG);
        if (s_act == CART_KEY_BACK || l_act == CART_KEY_BACK) has_back = true;
        if (s_act == CART_ACTION_HOME || l_act == CART_ACTION_HOME) has_home = true;
    }
    return has_back && has_home;
}

static uint16_t verify_and_decode_saved_count(void)
{
    assert(s_saved_len >= 8u);
    assert(s_saved[0] == (uint8_t)'K' && s_saved[1] == 1u);
    cart_rd_t tail = cart_rd_init(s_saved + s_saved_len - 4u, 4u);
    assert(cart_rd_u32(&tail) == fnv1a_checksum(s_saved, s_saved_len - 4u));
    cart_rd_t r = cart_rd_init(s_saved + 2u, s_saved_len - 6u);
    const uint16_t count = cart_rd_u16(&r);
    assert(count <= MOD_KEYS_CHOSEN);
    for (uint16_t i = 0u; i < count; ++i) {
        char sc_buf[CART_SCENE_ID_MAX];
        (void)cart_rd_u16(&r);
        const uint8_t press = cart_rd_u8(&r);
        (void)cart_rd_u8(&r);
        const uint8_t n = cart_rd_u8(&r);
        assert(n < CART_SCENE_ID_MAX && press <= CART_KEYS_LONG);
        cart_rd_bytes(&r, sc_buf, n);
    }
    assert(cart_rd_done(&r));
    return count;
}

static bool all_scenes_safe_after(
    mod_keys_t *m,
    const cart_keys_vch_DeviceConfig_t *cfg,
    const cart_keys_vch_slice_ChosenEntry_t *initial_chosen,
    bool was_accepted)
{
    if (!scene_has_back_and_home(m, cfg, "")) return false;
    for (size_t i = 0u; i < cfg->declared_scenes.len; ++i) {
        if (!scene_has_back_and_home(m, cfg, scene_id_to_str(cfg->declared_scenes.data[i]))) return false;
    }
    for (size_t i = 0u; i < cfg->board_scenes.len; ++i) {
        if (!scene_has_back_and_home(m, cfg, scene_id_to_str(cfg->board_scenes.data[i].scene))) return false;
    }
    if (!was_accepted) {
        for (size_t i = 0u; i < initial_chosen->len; ++i) {
            if (!scene_has_back_and_home(m, cfg, scene_id_to_str(initial_chosen->data[i].scene))) return false;
        }
    } else {
        cart_rd_t r = cart_rd_init(s_saved + 2u, s_saved_len - 6u);
        const uint16_t count = cart_rd_u16(&r);
        for (uint16_t i = 0u; i < count; ++i) {
            char sc_buf[CART_SCENE_ID_MAX];
            memset(sc_buf, 0, sizeof(sc_buf));
            (void)cart_rd_u16(&r);
            (void)cart_rd_u8(&r);
            (void)cart_rd_u8(&r);
            const uint8_t n = cart_rd_u8(&r);
            cart_rd_bytes(&r, sc_buf, n);
            if (!scene_has_back_and_home(m, cfg, sc_buf)) return false;
        }
    }
    return true;
}

static void run_oracle_case(size_t idx)
{
    const cart_keys_vch_apply_keys_op_case_t *tc = &cart_keys_vch_apply_keys_op_cases[idx];
    assert(tc->has_expected);

    const uint32_t missing_mask = build_device_and_scenes(&tc->input.cfg);
    encode_initial_chosen(&tc->input.initial_chosen);

    const mod_keys_cfg_t cfg = {
        .sys = &s_sys,
        .device = &s_dev,
        .missing = missing_mask,
        .changeable = tc->input.cfg.changeable,
        .light = tc->input.cfg.light,
        .scenes = {NULL, nth_scene_cb},
        .scene = cur_scene_cb,
        .act = act_cb,
        .load = tc->input.initial_chosen.len > 0u ? load_cb : NULL,
        .save = save_cb,
    };

    mod_keys_t *m = NULL;
    assert(mod_keys_create(&cfg, &m) == CART_OK);
    snapshot_observables(m, &tc->input.cfg);

    s_saves = 0u;
    s_saved_len = 0u;
    cart_keys_answer_t ans = {9u, {0}};
    cart_err_t err = CART_OK;

    if (tc->input.op.tag == CART_KEYS_VCH_KEYSOP_RESET) {
        err = mod_keys_reset(m, &ans);
    } else {
        const cart_keys_vch_SetReq_t *req = &tc->input.op.data.Set;
        err = mod_keys_set(m, scene_id_to_str(req->scene), (uint16_t)req->key,
                           map_press(&req->press), (uint32_t)req->action, &ans);
    }

    const bool accepted = (err == CART_OK && ans.result == CART_KEYS_DONE);
    cart_keys_vch_KeysOpOutcome_t actual;
    actual.err = map_err(err);
    actual.answer = map_answer(err, &ans);

    if (tc->input.op.tag == CART_KEYS_VCH_KEYSOP_SET && err == CART_OK) {
        const cart_keys_vch_SetReq_t *req = &tc->input.op.data.Set;
        actual.effective_target = (uint64_t)mod_keys_action(
            m, scene_id_to_str(req->scene), (uint16_t)req->key, map_press(&req->press));
    } else {
        actual.effective_target = 0ULL;
    }

    if (accepted) {
        assert(s_saves == 1u);
        actual.post_chosen_count = (uint64_t)verify_and_decode_saved_count();
        actual.unchanged_on_refuse = true;
    } else {
        assert(s_saves == 0u);
        const bool same = observables_unchanged(m, &tc->input.cfg);
        actual.unchanged_on_refuse = (s_saves == 0u) && same;
        actual.post_chosen_count = same ? (uint64_t)tc->input.initial_chosen.len : UINT64_MAX;
    }

    actual.all_scenes_safe = all_scenes_safe_after(m, &tc->input.cfg, &tc->input.initial_chosen, accepted);
    assert(cart_keys_vch_apply_keys_op_check_output(tc, &actual));

    mod_keys_destroy(m);
    assert(s_live == 0);
}

int main(void)
{
    assert(strcmp(CART_KEYS_VCH_ABI_VERSION, "vouch-c11-abi-v1") == 0);
    assert(CART_KEYS_VCH_APPLY_KEYS_OP_CASE_COUNT == 30u);

    for (size_t i = 0u; i < CART_KEYS_VCH_APPLY_KEYS_OP_CASE_COUNT; ++i) {
        run_oracle_case(i);
    }
    return 0;
}
