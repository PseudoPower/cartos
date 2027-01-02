#ifndef CART_KEYS_VCH_APPLY_KEYS_OP_H
#define CART_KEYS_VCH_APPLY_KEYS_OP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef VOUCH_C11_UNUSED
#if defined(__GNUC__) || defined(__clang__)
#define VOUCH_C11_UNUSED __attribute__((unused))
#else
#define VOUCH_C11_UNUSED
#endif
#endif

#ifndef CART_KEYS_VCH_ABI_VERSION
#define CART_KEYS_VCH_ABI_VERSION "vouch-c11-abi-v1"
#endif
#ifndef CART_KEYS_VCH_SIR_DIGEST
#define CART_KEYS_VCH_SIR_DIGEST "1f0993e7ca0c27a4f909fc4ffcbaaa6b32cf7d0c967b8333f1e07fe596a1a9c7"
#endif
#define CART_KEYS_VCH_APPLY_KEYS_OP_SIR_DIGEST "1f0993e7ca0c27a4f909fc4ffcbaaa6b32cf7d0c967b8333f1e07fe596a1a9c7"
#define CART_KEYS_VCH_APPLY_KEYS_OP_CASE_COUNT 30u

#ifndef CART_KEYS_VCH_FWD_CART_KEYS_VCH_KEYDEF_T_DEFINED
#define CART_KEYS_VCH_FWD_CART_KEYS_VCH_KEYDEF_T_DEFINED
typedef struct cart_keys_vch_KeyDef cart_keys_vch_KeyDef_t;
#endif

#ifndef CART_KEYS_VCH_FWD_CART_KEYS_VCH_BOARDSCENEDEF_T_DEFINED
#define CART_KEYS_VCH_FWD_CART_KEYS_VCH_BOARDSCENEDEF_T_DEFINED
typedef struct cart_keys_vch_BoardSceneDef cart_keys_vch_BoardSceneDef_t;
#endif

#ifndef CART_KEYS_VCH_FWD_CART_KEYS_VCH_SCENEACTIONDEF_T_DEFINED
#define CART_KEYS_VCH_FWD_CART_KEYS_VCH_SCENEACTIONDEF_T_DEFINED
typedef struct cart_keys_vch_SceneActionDef cart_keys_vch_SceneActionDef_t;
#endif

#ifndef CART_KEYS_VCH_TAG_CART_KEYS_VCH_PRESS_T_DEFINED
#define CART_KEYS_VCH_TAG_CART_KEYS_VCH_PRESS_T_DEFINED
typedef enum {
    CART_KEYS_VCH_PRESS_SHORT = 0,
    CART_KEYS_VCH_PRESS_LONG = 1
} cart_keys_vch_Press_tag_t;
#endif

#ifndef CART_KEYS_VCH_FWD_CART_KEYS_VCH_PRESS_T_DEFINED
#define CART_KEYS_VCH_FWD_CART_KEYS_VCH_PRESS_T_DEFINED
typedef struct cart_keys_vch_Press cart_keys_vch_Press_t;
#endif

#ifndef CART_KEYS_VCH_FWD_CART_KEYS_VCH_CHOSENENTRY_T_DEFINED
#define CART_KEYS_VCH_FWD_CART_KEYS_VCH_CHOSENENTRY_T_DEFINED
typedef struct cart_keys_vch_ChosenEntry cart_keys_vch_ChosenEntry_t;
#endif

#ifndef CART_KEYS_VCH_FWD_CART_KEYS_VCH_DEVICECONFIG_T_DEFINED
#define CART_KEYS_VCH_FWD_CART_KEYS_VCH_DEVICECONFIG_T_DEFINED
typedef struct cart_keys_vch_DeviceConfig cart_keys_vch_DeviceConfig_t;
#endif

#ifndef CART_KEYS_VCH_FWD_CART_KEYS_VCH_SETREQ_T_DEFINED
#define CART_KEYS_VCH_FWD_CART_KEYS_VCH_SETREQ_T_DEFINED
typedef struct cart_keys_vch_SetReq cart_keys_vch_SetReq_t;
#endif

#ifndef CART_KEYS_VCH_TAG_CART_KEYS_VCH_KEYSERR_T_DEFINED
#define CART_KEYS_VCH_TAG_CART_KEYS_VCH_KEYSERR_T_DEFINED
typedef enum {
    CART_KEYS_VCH_KEYSERR_OK = 0,
    CART_KEYS_VCH_KEYSERR_DENIED = 1,
    CART_KEYS_VCH_KEYSERR_NOTFOUND = 2,
    CART_KEYS_VCH_KEYSERR_QUOTA = 3
} cart_keys_vch_KeysErr_tag_t;
#endif

#ifndef CART_KEYS_VCH_FWD_CART_KEYS_VCH_KEYSERR_T_DEFINED
#define CART_KEYS_VCH_FWD_CART_KEYS_VCH_KEYSERR_T_DEFINED
typedef struct cart_keys_vch_KeysErr cart_keys_vch_KeysErr_t;
#endif

#ifndef CART_KEYS_VCH_TAG_CART_KEYS_VCH_KEYSANSWER_T_DEFINED
#define CART_KEYS_VCH_TAG_CART_KEYS_VCH_KEYSANSWER_T_DEFINED
typedef enum {
    CART_KEYS_VCH_KEYSANSWER_DONE = 0,
    CART_KEYS_VCH_KEYSANSWER_NOBACK = 1,
    CART_KEYS_VCH_KEYSANSWER_NOHOME = 2
} cart_keys_vch_KeysAnswer_tag_t;
#endif

#ifndef CART_KEYS_VCH_FWD_CART_KEYS_VCH_KEYSANSWER_T_DEFINED
#define CART_KEYS_VCH_FWD_CART_KEYS_VCH_KEYSANSWER_T_DEFINED
typedef struct cart_keys_vch_KeysAnswer cart_keys_vch_KeysAnswer_t;
#endif

#ifndef CART_KEYS_VCH_FWD_CART_KEYS_VCH_KEYSOPOUTCOME_T_DEFINED
#define CART_KEYS_VCH_FWD_CART_KEYS_VCH_KEYSOPOUTCOME_T_DEFINED
typedef struct cart_keys_vch_KeysOpOutcome cart_keys_vch_KeysOpOutcome_t;
#endif

#ifndef CART_KEYS_VCH_TAG_CART_KEYS_VCH_KEYSOP_T_DEFINED
#define CART_KEYS_VCH_TAG_CART_KEYS_VCH_KEYSOP_T_DEFINED
typedef enum {
    CART_KEYS_VCH_KEYSOP_SET = 0,
    CART_KEYS_VCH_KEYSOP_RESET = 1
} cart_keys_vch_KeysOp_tag_t;
#endif

#ifndef CART_KEYS_VCH_FWD_CART_KEYS_VCH_KEYSOP_T_DEFINED
#define CART_KEYS_VCH_FWD_CART_KEYS_VCH_KEYSOP_T_DEFINED
typedef struct cart_keys_vch_KeysOp cart_keys_vch_KeysOp_t;
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_SLICE_U64_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_SLICE_U64_T_DEFINED
typedef struct {
    const uint64_t *data;
    size_t len;
} cart_keys_vch_slice_u64_t;
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_KEYDEF_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_KEYDEF_T_DEFINED
struct cart_keys_vch_KeyDef {
    uint64_t id;
    bool missing;
    bool holds;
    bool fixed;
    uint64_t short_act;
    uint64_t long_act;
};
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_SLICE_KEYDEF_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_SLICE_KEYDEF_T_DEFINED
typedef struct {
    const cart_keys_vch_KeyDef_t *data;
    size_t len;
} cart_keys_vch_slice_KeyDef_t;
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_BOARDSCENEDEF_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_BOARDSCENEDEF_T_DEFINED
struct cart_keys_vch_BoardSceneDef {
    uint64_t scene;
    uint64_t key;
    uint64_t short_act;
    uint64_t long_act;
};
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_SLICE_BOARDSCENEDEF_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_SLICE_BOARDSCENEDEF_T_DEFINED
typedef struct {
    const cart_keys_vch_BoardSceneDef_t *data;
    size_t len;
} cart_keys_vch_slice_BoardSceneDef_t;
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_SCENEACTIONDEF_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_SCENEACTIONDEF_T_DEFINED
struct cart_keys_vch_SceneActionDef {
    uint64_t scene;
    uint64_t action;
};
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_SLICE_SCENEACTIONDEF_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_SLICE_SCENEACTIONDEF_T_DEFINED
typedef struct {
    const cart_keys_vch_SceneActionDef_t *data;
    size_t len;
} cart_keys_vch_slice_SceneActionDef_t;
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_PRESS_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_PRESS_T_DEFINED
struct cart_keys_vch_Press {
    cart_keys_vch_Press_tag_t tag;
};
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_CHOSENENTRY_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_CHOSENENTRY_T_DEFINED
struct cart_keys_vch_ChosenEntry {
    uint64_t scene;
    uint64_t key;
    cart_keys_vch_Press_t press;
    uint64_t action;
};
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_SLICE_CHOSENENTRY_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_SLICE_CHOSENENTRY_T_DEFINED
typedef struct {
    const cart_keys_vch_ChosenEntry_t *data;
    size_t len;
} cart_keys_vch_slice_ChosenEntry_t;
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_DEVICECONFIG_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_DEVICECONFIG_T_DEFINED
struct cart_keys_vch_DeviceConfig {
    bool changeable;
    bool light;
    cart_keys_vch_slice_KeyDef_t keys;
    cart_keys_vch_slice_BoardSceneDef_t board_scenes;
    cart_keys_vch_slice_u64_t declared_scenes;
    cart_keys_vch_slice_SceneActionDef_t scene_actions;
};
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_SETREQ_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_SETREQ_T_DEFINED
struct cart_keys_vch_SetReq {
    uint64_t scene;
    uint64_t key;
    cart_keys_vch_Press_t press;
    uint64_t action;
};
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_KEYSERR_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_KEYSERR_T_DEFINED
struct cart_keys_vch_KeysErr {
    cart_keys_vch_KeysErr_tag_t tag;
};
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_KEYSANSWER_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_KEYSANSWER_T_DEFINED
struct cart_keys_vch_KeysAnswer {
    cart_keys_vch_KeysAnswer_tag_t tag;
    union {
        uint64_t NoBack;
        uint64_t NoHome;
    } data;
};
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_KEYSOPOUTCOME_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_KEYSOPOUTCOME_T_DEFINED
struct cart_keys_vch_KeysOpOutcome {
    cart_keys_vch_KeysErr_t err;
    cart_keys_vch_KeysAnswer_t answer;
    uint64_t effective_target;
    uint64_t post_chosen_count;
    bool all_scenes_safe;
    bool unchanged_on_refuse;
};
#endif

#ifndef CART_KEYS_VCH_TY_CART_KEYS_VCH_KEYSOP_T_DEFINED
#define CART_KEYS_VCH_TY_CART_KEYS_VCH_KEYSOP_T_DEFINED
struct cart_keys_vch_KeysOp {
    cart_keys_vch_KeysOp_tag_t tag;
    union {
        cart_keys_vch_SetReq_t Set;
    } data;
};
#endif

#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_SLICE_U64_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_SLICE_U64_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_slice_u64(const cart_keys_vch_slice_u64_t *_vouch_a, const cart_keys_vch_slice_u64_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_KEYDEF_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_KEYDEF_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_KeyDef(const cart_keys_vch_KeyDef_t *_vouch_a, const cart_keys_vch_KeyDef_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_SLICE_KEYDEF_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_SLICE_KEYDEF_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_slice_KeyDef(const cart_keys_vch_slice_KeyDef_t *_vouch_a, const cart_keys_vch_slice_KeyDef_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_BOARDSCENEDEF_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_BOARDSCENEDEF_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_BoardSceneDef(const cart_keys_vch_BoardSceneDef_t *_vouch_a, const cart_keys_vch_BoardSceneDef_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_SLICE_BOARDSCENEDEF_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_SLICE_BOARDSCENEDEF_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_slice_BoardSceneDef(const cart_keys_vch_slice_BoardSceneDef_t *_vouch_a, const cart_keys_vch_slice_BoardSceneDef_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_SCENEACTIONDEF_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_SCENEACTIONDEF_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_SceneActionDef(const cart_keys_vch_SceneActionDef_t *_vouch_a, const cart_keys_vch_SceneActionDef_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_SLICE_SCENEACTIONDEF_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_SLICE_SCENEACTIONDEF_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_slice_SceneActionDef(const cart_keys_vch_slice_SceneActionDef_t *_vouch_a, const cart_keys_vch_slice_SceneActionDef_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_PRESS_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_PRESS_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_Press(const cart_keys_vch_Press_t *_vouch_a, const cart_keys_vch_Press_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_CHOSENENTRY_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_CHOSENENTRY_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_ChosenEntry(const cart_keys_vch_ChosenEntry_t *_vouch_a, const cart_keys_vch_ChosenEntry_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_SLICE_CHOSENENTRY_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_SLICE_CHOSENENTRY_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_slice_ChosenEntry(const cart_keys_vch_slice_ChosenEntry_t *_vouch_a, const cart_keys_vch_slice_ChosenEntry_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_DEVICECONFIG_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_DEVICECONFIG_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_DeviceConfig(const cart_keys_vch_DeviceConfig_t *_vouch_a, const cart_keys_vch_DeviceConfig_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_SETREQ_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_SETREQ_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_SetReq(const cart_keys_vch_SetReq_t *_vouch_a, const cart_keys_vch_SetReq_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_KEYSERR_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_KEYSERR_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_KeysErr(const cart_keys_vch_KeysErr_t *_vouch_a, const cart_keys_vch_KeysErr_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_KEYSANSWER_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_KEYSANSWER_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_KeysAnswer(const cart_keys_vch_KeysAnswer_t *_vouch_a, const cart_keys_vch_KeysAnswer_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_KEYSOPOUTCOME_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_KEYSOPOUTCOME_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_KeysOpOutcome(const cart_keys_vch_KeysOpOutcome_t *_vouch_a, const cart_keys_vch_KeysOpOutcome_t *_vouch_b);
#endif
#ifndef CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_KEYSOP_DEFINED
#define CART_KEYS_VCH_EQ_FWD_CART_KEYS_VCH_EQ_KEYSOP_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_KeysOp(const cart_keys_vch_KeysOp_t *_vouch_a, const cart_keys_vch_KeysOp_t *_vouch_b);
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_SLICE_U64_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_SLICE_U64_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_slice_u64(const cart_keys_vch_slice_u64_t *_vouch_a, const cart_keys_vch_slice_u64_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (_vouch_a->len != _vouch_b->len) { return false; }
    for (size_t _vouch_i = (size_t)0u; _vouch_i < _vouch_a->len; ++_vouch_i) {
        if (!((bool)((_vouch_a->data[_vouch_i]) == (_vouch_b->data[_vouch_i])))) { return false; }
    }
    return true;
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_KEYDEF_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_KEYDEF_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_KeyDef(const cart_keys_vch_KeyDef_t *_vouch_a, const cart_keys_vch_KeyDef_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (!((bool)((_vouch_a->id) == (_vouch_b->id)))) { return false; }
    if (!((bool)((_vouch_a->missing) == (_vouch_b->missing)))) { return false; }
    if (!((bool)((_vouch_a->holds) == (_vouch_b->holds)))) { return false; }
    if (!((bool)((_vouch_a->fixed) == (_vouch_b->fixed)))) { return false; }
    if (!((bool)((_vouch_a->short_act) == (_vouch_b->short_act)))) { return false; }
    if (!((bool)((_vouch_a->long_act) == (_vouch_b->long_act)))) { return false; }
    return true;
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_SLICE_KEYDEF_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_SLICE_KEYDEF_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_slice_KeyDef(const cart_keys_vch_slice_KeyDef_t *_vouch_a, const cart_keys_vch_slice_KeyDef_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (_vouch_a->len != _vouch_b->len) { return false; }
    for (size_t _vouch_i = (size_t)0u; _vouch_i < _vouch_a->len; ++_vouch_i) {
        if (!(cart_keys_vch_eq_KeyDef(&(_vouch_a->data[_vouch_i]), &(_vouch_b->data[_vouch_i])))) { return false; }
    }
    return true;
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_BOARDSCENEDEF_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_BOARDSCENEDEF_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_BoardSceneDef(const cart_keys_vch_BoardSceneDef_t *_vouch_a, const cart_keys_vch_BoardSceneDef_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (!((bool)((_vouch_a->scene) == (_vouch_b->scene)))) { return false; }
    if (!((bool)((_vouch_a->key) == (_vouch_b->key)))) { return false; }
    if (!((bool)((_vouch_a->short_act) == (_vouch_b->short_act)))) { return false; }
    if (!((bool)((_vouch_a->long_act) == (_vouch_b->long_act)))) { return false; }
    return true;
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_SLICE_BOARDSCENEDEF_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_SLICE_BOARDSCENEDEF_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_slice_BoardSceneDef(const cart_keys_vch_slice_BoardSceneDef_t *_vouch_a, const cart_keys_vch_slice_BoardSceneDef_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (_vouch_a->len != _vouch_b->len) { return false; }
    for (size_t _vouch_i = (size_t)0u; _vouch_i < _vouch_a->len; ++_vouch_i) {
        if (!(cart_keys_vch_eq_BoardSceneDef(&(_vouch_a->data[_vouch_i]), &(_vouch_b->data[_vouch_i])))) { return false; }
    }
    return true;
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_SCENEACTIONDEF_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_SCENEACTIONDEF_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_SceneActionDef(const cart_keys_vch_SceneActionDef_t *_vouch_a, const cart_keys_vch_SceneActionDef_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (!((bool)((_vouch_a->scene) == (_vouch_b->scene)))) { return false; }
    if (!((bool)((_vouch_a->action) == (_vouch_b->action)))) { return false; }
    return true;
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_SLICE_SCENEACTIONDEF_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_SLICE_SCENEACTIONDEF_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_slice_SceneActionDef(const cart_keys_vch_slice_SceneActionDef_t *_vouch_a, const cart_keys_vch_slice_SceneActionDef_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (_vouch_a->len != _vouch_b->len) { return false; }
    for (size_t _vouch_i = (size_t)0u; _vouch_i < _vouch_a->len; ++_vouch_i) {
        if (!(cart_keys_vch_eq_SceneActionDef(&(_vouch_a->data[_vouch_i]), &(_vouch_b->data[_vouch_i])))) { return false; }
    }
    return true;
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_PRESS_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_PRESS_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_Press(const cart_keys_vch_Press_t *_vouch_a, const cart_keys_vch_Press_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (_vouch_a->tag != _vouch_b->tag) { return false; }
    return true;
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_CHOSENENTRY_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_CHOSENENTRY_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_ChosenEntry(const cart_keys_vch_ChosenEntry_t *_vouch_a, const cart_keys_vch_ChosenEntry_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (!((bool)((_vouch_a->scene) == (_vouch_b->scene)))) { return false; }
    if (!((bool)((_vouch_a->key) == (_vouch_b->key)))) { return false; }
    if (!(cart_keys_vch_eq_Press(&(_vouch_a->press), &(_vouch_b->press)))) { return false; }
    if (!((bool)((_vouch_a->action) == (_vouch_b->action)))) { return false; }
    return true;
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_SLICE_CHOSENENTRY_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_SLICE_CHOSENENTRY_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_slice_ChosenEntry(const cart_keys_vch_slice_ChosenEntry_t *_vouch_a, const cart_keys_vch_slice_ChosenEntry_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (_vouch_a->len != _vouch_b->len) { return false; }
    for (size_t _vouch_i = (size_t)0u; _vouch_i < _vouch_a->len; ++_vouch_i) {
        if (!(cart_keys_vch_eq_ChosenEntry(&(_vouch_a->data[_vouch_i]), &(_vouch_b->data[_vouch_i])))) { return false; }
    }
    return true;
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_DEVICECONFIG_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_DEVICECONFIG_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_DeviceConfig(const cart_keys_vch_DeviceConfig_t *_vouch_a, const cart_keys_vch_DeviceConfig_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (!((bool)((_vouch_a->changeable) == (_vouch_b->changeable)))) { return false; }
    if (!((bool)((_vouch_a->light) == (_vouch_b->light)))) { return false; }
    if (!(cart_keys_vch_eq_slice_KeyDef(&(_vouch_a->keys), &(_vouch_b->keys)))) { return false; }
    if (!(cart_keys_vch_eq_slice_BoardSceneDef(&(_vouch_a->board_scenes), &(_vouch_b->board_scenes)))) { return false; }
    if (!(cart_keys_vch_eq_slice_u64(&(_vouch_a->declared_scenes), &(_vouch_b->declared_scenes)))) { return false; }
    if (!(cart_keys_vch_eq_slice_SceneActionDef(&(_vouch_a->scene_actions), &(_vouch_b->scene_actions)))) { return false; }
    return true;
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_SETREQ_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_SETREQ_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_SetReq(const cart_keys_vch_SetReq_t *_vouch_a, const cart_keys_vch_SetReq_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (!((bool)((_vouch_a->scene) == (_vouch_b->scene)))) { return false; }
    if (!((bool)((_vouch_a->key) == (_vouch_b->key)))) { return false; }
    if (!(cart_keys_vch_eq_Press(&(_vouch_a->press), &(_vouch_b->press)))) { return false; }
    if (!((bool)((_vouch_a->action) == (_vouch_b->action)))) { return false; }
    return true;
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_KEYSERR_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_KEYSERR_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_KeysErr(const cart_keys_vch_KeysErr_t *_vouch_a, const cart_keys_vch_KeysErr_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (_vouch_a->tag != _vouch_b->tag) { return false; }
    return true;
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_KEYSANSWER_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_KEYSANSWER_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_KeysAnswer(const cart_keys_vch_KeysAnswer_t *_vouch_a, const cart_keys_vch_KeysAnswer_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (_vouch_a->tag != _vouch_b->tag) { return false; }
    switch (_vouch_a->tag) {
    case CART_KEYS_VCH_KEYSANSWER_DONE: return true;
    case CART_KEYS_VCH_KEYSANSWER_NOBACK: return (bool)((_vouch_a->data.NoBack) == (_vouch_b->data.NoBack));
    case CART_KEYS_VCH_KEYSANSWER_NOHOME: return (bool)((_vouch_a->data.NoHome) == (_vouch_b->data.NoHome));
    default: return false;
    }
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_KEYSOPOUTCOME_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_KEYSOPOUTCOME_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_KeysOpOutcome(const cart_keys_vch_KeysOpOutcome_t *_vouch_a, const cart_keys_vch_KeysOpOutcome_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (!(cart_keys_vch_eq_KeysErr(&(_vouch_a->err), &(_vouch_b->err)))) { return false; }
    if (!(cart_keys_vch_eq_KeysAnswer(&(_vouch_a->answer), &(_vouch_b->answer)))) { return false; }
    if (!((bool)((_vouch_a->effective_target) == (_vouch_b->effective_target)))) { return false; }
    if (!((bool)((_vouch_a->post_chosen_count) == (_vouch_b->post_chosen_count)))) { return false; }
    if (!((bool)((_vouch_a->all_scenes_safe) == (_vouch_b->all_scenes_safe)))) { return false; }
    if (!((bool)((_vouch_a->unchanged_on_refuse) == (_vouch_b->unchanged_on_refuse)))) { return false; }
    return true;
}
#endif

#ifndef CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_KEYSOP_DEFINED
#define CART_KEYS_VCH_EQ_CART_KEYS_VCH_EQ_KEYSOP_DEFINED
VOUCH_C11_UNUSED static inline bool cart_keys_vch_eq_KeysOp(const cart_keys_vch_KeysOp_t *_vouch_a, const cart_keys_vch_KeysOp_t *_vouch_b) {
    if (_vouch_a == _vouch_b) { return true; }
    if (_vouch_a == NULL || _vouch_b == NULL) { return false; }
    if (_vouch_a->tag != _vouch_b->tag) { return false; }
    switch (_vouch_a->tag) {
    case CART_KEYS_VCH_KEYSOP_SET: return cart_keys_vch_eq_SetReq(&(_vouch_a->data.Set), &(_vouch_b->data.Set));
    case CART_KEYS_VCH_KEYSOP_RESET: return true;
    default: return false;
    }
}
#endif

#ifndef CART_KEYS_VCH_CASE_KIND_T_DEFINED
#define CART_KEYS_VCH_CASE_KIND_T_DEFINED
typedef enum {
    CART_KEYS_VCH_CASE_DECISION_EXACT = 0,
    CART_KEYS_VCH_CASE_DECISION_WHERE = 1,
    CART_KEYS_VCH_CASE_SAMPLED_ORACLE = 2,
    CART_KEYS_VCH_CASE_CORPUS_REGRESSION = 3
} cart_keys_vch_case_kind_t;
#endif

typedef struct {
    cart_keys_vch_DeviceConfig_t cfg;
    cart_keys_vch_slice_ChosenEntry_t initial_chosen;
    cart_keys_vch_KeysOp_t op;
} cart_keys_vch_apply_keys_op_input_t;

typedef struct {
    const char *name;
    cart_keys_vch_case_kind_t kind;
    cart_keys_vch_apply_keys_op_input_t input;
    bool has_expected;
    cart_keys_vch_KeysOpOutcome_t expected;
} cart_keys_vch_apply_keys_op_case_t;

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_0[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 2ULL, .missing = false, .holds = true, .fixed = false, .short_act = 129ULL, .long_act = 129ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_1[1] = {
    1ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_SceneActionDef_t cart_keys_vch_apply_keys_op_vec_2[1] = {
    { .scene = 1ULL, .action = 64ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_3[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_4[1] = {
    1ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_5[2] = {
    { .id = 1ULL, .missing = false, .holds = false, .fixed = false, .short_act = 128ULL, .long_act = 0ULL },
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_6[1] = {
    1ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_SceneActionDef_t cart_keys_vch_apply_keys_op_vec_7[1] = {
    { .scene = 1ULL, .action = 64ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_ChosenEntry_t cart_keys_vch_apply_keys_op_vec_8[1] = {
    { .scene = 1ULL, .key = 9ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 64ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_9[2] = {
    { .id = 0ULL, .missing = false, .holds = true, .fixed = true, .short_act = 134ULL, .long_act = 135ULL },
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_10[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 2ULL, .missing = false, .holds = true, .fixed = false, .short_act = 129ULL, .long_act = 129ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_BoardSceneDef_t cart_keys_vch_apply_keys_op_vec_11[1] = {
    { .scene = 1ULL, .key = 2ULL, .short_act = 4ULL, .long_act = 129ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_12[1] = {
    1ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_ChosenEntry_t cart_keys_vch_apply_keys_op_vec_13[1] = {
    { .scene = 0ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_14[3] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL },
    { .id = 11ULL, .missing = false, .holds = true, .fixed = false, .short_act = 5ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_15[1] = {
    1ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_SceneActionDef_t cart_keys_vch_apply_keys_op_vec_16[1] = {
    { .scene = 1ULL, .action = 64ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_ChosenEntry_t cart_keys_vch_apply_keys_op_vec_17[2] = {
    { .scene = 0ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 1ULL, .key = 11ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 64ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_18[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 2ULL, .missing = false, .holds = true, .fixed = false, .short_act = 129ULL, .long_act = 129ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_19[1] = {
    1ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_SceneActionDef_t cart_keys_vch_apply_keys_op_vec_20[1] = {
    { .scene = 1ULL, .action = 64ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_21[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 2ULL, .missing = false, .holds = true, .fixed = false, .short_act = 129ULL, .long_act = 129ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_22[1] = {
    1ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_23[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 8ULL, .missing = true, .holds = true, .fixed = false, .short_act = 128ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_24[1] = {
    1ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_25[1] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_26[1] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_27[2] = {
    1ULL,
    2ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_28[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_BoardSceneDef_t cart_keys_vch_apply_keys_op_vec_29[1] = {
    { .scene = 3ULL, .key = 10ULL, .short_act = 4ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_30[1] = {
    1ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_31[2] = {
    { .id = 0ULL, .missing = false, .holds = true, .fixed = true, .short_act = 134ULL, .long_act = 135ULL },
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_32[2] = {
    { .id = 1ULL, .missing = false, .holds = false, .fixed = false, .short_act = 128ULL, .long_act = 0ULL },
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_33[2] = {
    { .id = 1ULL, .missing = false, .holds = false, .fixed = false, .short_act = 128ULL, .long_act = 0ULL },
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_34[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_35[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_36[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_37[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_38[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_39[2] = {
    1ULL,
    2ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_SceneActionDef_t cart_keys_vch_apply_keys_op_vec_40[2] = {
    { .scene = 1ULL, .action = 64ULL },
    { .scene = 2ULL, .action = 70ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_41[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_42[2] = {
    1ULL,
    2ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_SceneActionDef_t cart_keys_vch_apply_keys_op_vec_43[2] = {
    { .scene = 1ULL, .action = 64ULL },
    { .scene = 2ULL, .action = 70ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_44[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_45[1] = {
    1ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_SceneActionDef_t cart_keys_vch_apply_keys_op_vec_46[1] = {
    { .scene = 1ULL, .action = 64ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_47[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 2ULL, .missing = false, .holds = true, .fixed = false, .short_act = 129ULL, .long_act = 129ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_BoardSceneDef_t cart_keys_vch_apply_keys_op_vec_48[1] = {
    { .scene = 1ULL, .key = 2ULL, .short_act = 4ULL, .long_act = 129ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_49[1] = {
    1ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_SceneActionDef_t cart_keys_vch_apply_keys_op_vec_50[1] = {
    { .scene = 1ULL, .action = 66ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_ChosenEntry_t cart_keys_vch_apply_keys_op_vec_51[2] = {
    { .scene = 0ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 1ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 66ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_52[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_53[2] = {
    1ULL,
    2ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_ChosenEntry_t cart_keys_vch_apply_keys_op_vec_54[2] = {
    { .scene = 0ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 1ULL },
    { .scene = 3ULL, .key = 9ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_55[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 2ULL, .missing = false, .holds = true, .fixed = false, .short_act = 129ULL, .long_act = 129ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_BoardSceneDef_t cart_keys_vch_apply_keys_op_vec_56[2] = {
    { .scene = 1ULL, .key = 2ULL, .short_act = 255ULL, .long_act = 129ULL },
    { .scene = 1ULL, .key = 2ULL, .short_act = 4ULL, .long_act = 255ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_57[1] = {
    1ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_ChosenEntry_t cart_keys_vch_apply_keys_op_vec_58[1] = {
    { .scene = 1ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_59[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_BoardSceneDef_t cart_keys_vch_apply_keys_op_vec_60[1] = {
    { .scene = 1ULL, .key = 9ULL, .short_act = 4ULL, .long_act = 128ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_61[1] = {
    1ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_ChosenEntry_t cart_keys_vch_apply_keys_op_vec_62[1] = {
    { .scene = 1ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 1ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_63[2] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_BoardSceneDef_t cart_keys_vch_apply_keys_op_vec_64[1] = {
    { .scene = 1ULL, .key = 9ULL, .short_act = 4ULL, .long_act = 2ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_65[1] = {
    1ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_ChosenEntry_t cart_keys_vch_apply_keys_op_vec_66[2] = {
    { .scene = 1ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 1ULL },
    { .scene = 1ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 128ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_67[10] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 2ULL, .missing = false, .holds = true, .fixed = false, .short_act = 129ULL, .long_act = 129ULL },
    { .id = 3ULL, .missing = false, .holds = true, .fixed = false, .short_act = 130ULL, .long_act = 130ULL },
    { .id = 4ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL },
    { .id = 5ULL, .missing = false, .holds = true, .fixed = false, .short_act = 5ULL, .long_act = 0ULL },
    { .id = 6ULL, .missing = false, .holds = true, .fixed = false, .short_act = 0ULL, .long_act = 0ULL },
    { .id = 7ULL, .missing = false, .holds = true, .fixed = false, .short_act = 0ULL, .long_act = 0ULL },
    { .id = 8ULL, .missing = false, .holds = true, .fixed = false, .short_act = 0ULL, .long_act = 0ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL },
    { .id = 11ULL, .missing = false, .holds = true, .fixed = false, .short_act = 5ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_68[2] = {
    1ULL,
    2ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_ChosenEntry_t cart_keys_vch_apply_keys_op_vec_69[48] = {
    { .scene = 0ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 8ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 8ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 11ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 11ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 1ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 8ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 8ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 11ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 11ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 2ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_70[10] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 2ULL, .missing = false, .holds = true, .fixed = false, .short_act = 129ULL, .long_act = 129ULL },
    { .id = 3ULL, .missing = false, .holds = true, .fixed = false, .short_act = 130ULL, .long_act = 130ULL },
    { .id = 4ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL },
    { .id = 5ULL, .missing = false, .holds = true, .fixed = false, .short_act = 5ULL, .long_act = 0ULL },
    { .id = 6ULL, .missing = false, .holds = true, .fixed = false, .short_act = 0ULL, .long_act = 0ULL },
    { .id = 7ULL, .missing = false, .holds = true, .fixed = false, .short_act = 0ULL, .long_act = 0ULL },
    { .id = 8ULL, .missing = false, .holds = true, .fixed = false, .short_act = 0ULL, .long_act = 0ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL },
    { .id = 11ULL, .missing = false, .holds = true, .fixed = false, .short_act = 5ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_71[2] = {
    1ULL,
    2ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_ChosenEntry_t cart_keys_vch_apply_keys_op_vec_72[48] = {
    { .scene = 0ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 8ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 8ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 11ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 11ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 1ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 8ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 8ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 11ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 11ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 2ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_KeyDef_t cart_keys_vch_apply_keys_op_vec_73[10] = {
    { .id = 9ULL, .missing = false, .holds = true, .fixed = false, .short_act = 1ULL, .long_act = 128ULL },
    { .id = 2ULL, .missing = false, .holds = true, .fixed = false, .short_act = 129ULL, .long_act = 129ULL },
    { .id = 3ULL, .missing = false, .holds = true, .fixed = false, .short_act = 130ULL, .long_act = 130ULL },
    { .id = 4ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL },
    { .id = 5ULL, .missing = false, .holds = true, .fixed = false, .short_act = 5ULL, .long_act = 0ULL },
    { .id = 6ULL, .missing = false, .holds = true, .fixed = false, .short_act = 0ULL, .long_act = 0ULL },
    { .id = 7ULL, .missing = false, .holds = true, .fixed = false, .short_act = 0ULL, .long_act = 0ULL },
    { .id = 8ULL, .missing = false, .holds = true, .fixed = false, .short_act = 0ULL, .long_act = 0ULL },
    { .id = 10ULL, .missing = false, .holds = true, .fixed = false, .short_act = 4ULL, .long_act = 0ULL },
    { .id = 11ULL, .missing = false, .holds = true, .fixed = false, .short_act = 5ULL, .long_act = 0ULL }
};

VOUCH_C11_UNUSED static const uint64_t cart_keys_vch_apply_keys_op_vec_74[2] = {
    1ULL,
    2ULL
};

VOUCH_C11_UNUSED static const cart_keys_vch_ChosenEntry_t cart_keys_vch_apply_keys_op_vec_75[48] = {
    { .scene = 0ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 8ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 8ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 0ULL, .key = 11ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL },
    { .scene = 0ULL, .key = 11ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL },
    { .scene = 1ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 8ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 8ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 1ULL, .key = 11ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 4ULL },
    { .scene = 1ULL, .key = 11ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 4ULL },
    { .scene = 2ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 3ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 4ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 5ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 6ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL },
    { .scene = 2ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 5ULL },
    { .scene = 2ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 5ULL }
};

VOUCH_C11_UNUSED static const cart_keys_vch_apply_keys_op_case_t cart_keys_vch_apply_keys_op_cases[30] = {
    {
        .name = "DEC_KEYS_001",
        .kind = CART_KEYS_VCH_CASE_DECISION_EXACT,
        .input = { .cfg = { .changeable = false, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_0, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_1, .len = (size_t)1u }, .scene_actions = { .data = cart_keys_vch_apply_keys_op_vec_2, .len = (size_t)1u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_DENIED }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "DEC_KEYS_002",
        .kind = CART_KEYS_VCH_CASE_DECISION_EXACT,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_3, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_4, .len = (size_t)1u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 9ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_OK }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_NOBACK, .data = { .NoBack = 0ULL } }, .effective_target = 1ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "DEC_KEYS_003",
        .kind = CART_KEYS_VCH_CASE_DECISION_EXACT,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_5, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_6, .len = (size_t)1u }, .scene_actions = { .data = cart_keys_vch_apply_keys_op_vec_7, .len = (size_t)1u } }, .initial_chosen = { .data = cart_keys_vch_apply_keys_op_vec_8, .len = (size_t)1u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 1ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_OK }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_NOHOME, .data = { .NoHome = 1ULL } }, .effective_target = 128ULL, .post_chosen_count = 1ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "DEC_KEYS_004",
        .kind = CART_KEYS_VCH_CASE_DECISION_EXACT,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_9, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = NULL, .len = (size_t)0u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 0ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 1ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_DENIED }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "DEC_KEYS_005",
        .kind = CART_KEYS_VCH_CASE_DECISION_EXACT,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_10, .len = (size_t)2u }, .board_scenes = { .data = cart_keys_vch_apply_keys_op_vec_11, .len = (size_t)1u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_12, .len = (size_t)1u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = cart_keys_vch_apply_keys_op_vec_13, .len = (size_t)1u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 129ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_OK }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 129ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "DEC_KEYS_006",
        .kind = CART_KEYS_VCH_CASE_DECISION_EXACT,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_14, .len = (size_t)3u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_15, .len = (size_t)1u }, .scene_actions = { .data = cart_keys_vch_apply_keys_op_vec_16, .len = (size_t)1u } }, .initial_chosen = { .data = cart_keys_vch_apply_keys_op_vec_17, .len = (size_t)2u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_RESET, .data = { .Set = { .scene = 0ULL, .key = 0ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 0ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_OK }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_0",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = false, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_18, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_19, .len = (size_t)1u }, .scene_actions = { .data = cart_keys_vch_apply_keys_op_vec_20, .len = (size_t)1u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_DENIED }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_1",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = false, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_21, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_22, .len = (size_t)1u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_RESET, .data = { .Set = { .scene = 0ULL, .key = 0ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 0ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_DENIED }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_2",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_23, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_24, .len = (size_t)1u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 8ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_NOTFOUND }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_3",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_25, .len = (size_t)1u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = NULL, .len = (size_t)0u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 99ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_NOTFOUND }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_4",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_26, .len = (size_t)1u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_27, .len = (size_t)2u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 4ULL, .key = 9ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_NOTFOUND }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_5",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_28, .len = (size_t)2u }, .board_scenes = { .data = cart_keys_vch_apply_keys_op_vec_29, .len = (size_t)1u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_30, .len = (size_t)1u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 3ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_NOTFOUND }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_6",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_31, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = NULL, .len = (size_t)0u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 0ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 135ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_DENIED }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_7",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_32, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = NULL, .len = (size_t)0u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 1ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 2ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_DENIED }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_8",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_33, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = NULL, .len = (size_t)0u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 1ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_OK }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 2ULL, .post_chosen_count = 1ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_9",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = false, .keys = { .data = cart_keys_vch_apply_keys_op_vec_34, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = NULL, .len = (size_t)0u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 131ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_NOTFOUND }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_10",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_35, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = NULL, .len = (size_t)0u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 132ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_OK }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 132ULL, .post_chosen_count = 1ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_11",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_36, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = NULL, .len = (size_t)0u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 3ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_NOTFOUND }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_12",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_37, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = NULL, .len = (size_t)0u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 135ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_NOTFOUND }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_13",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_38, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_39, .len = (size_t)2u }, .scene_actions = { .data = cart_keys_vch_apply_keys_op_vec_40, .len = (size_t)2u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 1ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 64ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_OK }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 64ULL, .post_chosen_count = 1ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_14",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_41, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_42, .len = (size_t)2u }, .scene_actions = { .data = cart_keys_vch_apply_keys_op_vec_43, .len = (size_t)2u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 2ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 64ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_NOTFOUND }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_15",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_44, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_45, .len = (size_t)1u }, .scene_actions = { .data = cart_keys_vch_apply_keys_op_vec_46, .len = (size_t)1u } }, .initial_chosen = { .data = NULL, .len = (size_t)0u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_LONG }, .action = 64ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_NOTFOUND }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_16",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_47, .len = (size_t)2u }, .board_scenes = { .data = cart_keys_vch_apply_keys_op_vec_48, .len = (size_t)1u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_49, .len = (size_t)1u }, .scene_actions = { .data = cart_keys_vch_apply_keys_op_vec_50, .len = (size_t)1u } }, .initial_chosen = { .data = cart_keys_vch_apply_keys_op_vec_51, .len = (size_t)2u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 1ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 255ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_OK }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 2ULL, .post_chosen_count = 1ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_17",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_52, .len = (size_t)2u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_53, .len = (size_t)2u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = cart_keys_vch_apply_keys_op_vec_54, .len = (size_t)2u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 0ULL, .key = 10ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_OK }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_NOBACK, .data = { .NoBack = 3ULL } }, .effective_target = 1ULL, .post_chosen_count = 2ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_18",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_55, .len = (size_t)2u }, .board_scenes = { .data = cart_keys_vch_apply_keys_op_vec_56, .len = (size_t)2u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_57, .len = (size_t)1u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = cart_keys_vch_apply_keys_op_vec_58, .len = (size_t)1u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 1ULL, .key = 2ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 255ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_OK }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 4ULL, .post_chosen_count = 0ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_19",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_59, .len = (size_t)2u }, .board_scenes = { .data = cart_keys_vch_apply_keys_op_vec_60, .len = (size_t)1u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_61, .len = (size_t)1u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = cart_keys_vch_apply_keys_op_vec_62, .len = (size_t)1u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_RESET, .data = { .Set = { .scene = 0ULL, .key = 0ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 0ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_OK }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_NOBACK, .data = { .NoBack = 1ULL } }, .effective_target = 0ULL, .post_chosen_count = 1ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_20",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_63, .len = (size_t)2u }, .board_scenes = { .data = cart_keys_vch_apply_keys_op_vec_64, .len = (size_t)1u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_65, .len = (size_t)1u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = cart_keys_vch_apply_keys_op_vec_66, .len = (size_t)2u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_RESET, .data = { .Set = { .scene = 0ULL, .key = 0ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 0ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_OK }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_NOBACK, .data = { .NoBack = 1ULL } }, .effective_target = 0ULL, .post_chosen_count = 2ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_21",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_67, .len = (size_t)10u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_68, .len = (size_t)2u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = cart_keys_vch_apply_keys_op_vec_69, .len = (size_t)48u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 2ULL, .key = 8ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_QUOTA }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 0ULL, .post_chosen_count = 48ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_22",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_70, .len = (size_t)10u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_71, .len = (size_t)2u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = cart_keys_vch_apply_keys_op_vec_72, .len = (size_t)48u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 2ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 2ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_OK }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 2ULL, .post_chosen_count = 48ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    },
    {
        .name = "sample_23",
        .kind = CART_KEYS_VCH_CASE_SAMPLED_ORACLE,
        .input = { .cfg = { .changeable = true, .light = true, .keys = { .data = cart_keys_vch_apply_keys_op_vec_73, .len = (size_t)10u }, .board_scenes = { .data = NULL, .len = (size_t)0u }, .declared_scenes = { .data = cart_keys_vch_apply_keys_op_vec_74, .len = (size_t)2u }, .scene_actions = { .data = NULL, .len = (size_t)0u } }, .initial_chosen = { .data = cart_keys_vch_apply_keys_op_vec_75, .len = (size_t)48u }, .op = { .tag = CART_KEYS_VCH_KEYSOP_SET, .data = { .Set = { .scene = 2ULL, .key = 7ULL, .press = { .tag = CART_KEYS_VCH_PRESS_SHORT }, .action = 255ULL } } } },
        .has_expected = true,
        .expected = { .err = { .tag = CART_KEYS_VCH_KEYSERR_OK }, .answer = { .tag = CART_KEYS_VCH_KEYSANSWER_DONE, .data = { .NoBack = 0ULL } }, .effective_target = 2ULL, .post_chosen_count = 47ULL, .all_scenes_safe = true, .unchanged_on_refuse = true }
    }
};

/* Returns true iff _vouch_tc != NULL, _vouch_actual != NULL, _vouch_tc->has_expected is true,
* and *_vouch_actual structurally matches _vouch_tc->expected. Returns false when
* !_vouch_tc->has_expected (no concrete oracle value attached). */
VOUCH_C11_UNUSED static inline bool cart_keys_vch_apply_keys_op_check_output(
    const cart_keys_vch_apply_keys_op_case_t *_vouch_tc,
    const cart_keys_vch_KeysOpOutcome_t *_vouch_actual)
{
    if (_vouch_tc == NULL || _vouch_actual == NULL || !_vouch_tc->has_expected) {
        return false;
    }
    return cart_keys_vch_eq_KeysOpOutcome(&(_vouch_tc->expected), &(*_vouch_actual));
}

#endif /* CART_KEYS_VCH_APPLY_KEYS_OP_H */
