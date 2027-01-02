#include "paper_keys.h"

#define CAN_HOLD  CART_KEYS_HOLDS
#define NOTHING   CART_ACTION_NONE
#define LENGTH(a) (uint8_t)(sizeof(a) / sizeof((a)[0]))

static const mod_keys_key_t keys[] = {
    {PAPER_KEY_COVER_PREV, "屏幕下方左键", CART_KEYS_BELOW, CAN_HOLD, {CART_KEY_PREV, NOTHING}},
    {PAPER_KEY_COVER_HOME, "屏幕下方中间键", CART_KEYS_BELOW, CAN_HOLD, {CART_KEY_BACK, CART_ACTION_HOME}},
    {PAPER_KEY_COVER_NEXT, "屏幕下方右键", CART_KEYS_BELOW, CAN_HOLD, {CART_KEY_NEXT, NOTHING}},
    {PAPER_KEY_VOLUME_UP, "音量 +", CART_KEYS_RIGHT, CAN_HOLD, {CART_ACTION_VOLUME_UP, CART_ACTION_VOLUME_UP}},
    {PAPER_KEY_VOLUME_DOWN, "音量 -", CART_KEYS_RIGHT, CAN_HOLD, {CART_ACTION_VOLUME_DOWN, CART_ACTION_VOLUME_DOWN}},
    /* Five seconds change to the other firmware, where there is one. */
    {PAPER_KEY_BOOT, "BOOT 键", CART_KEYS_RIGHT, CART_KEYS_TAKEN, {CART_ACTION_HOME, NOTHING}},
    /* Listed only: the board takes care of it itself. */
    {PAPER_KEY_POWER, "电源键", CART_KEYS_RIGHT, CAN_HOLD | CART_KEYS_FIXED, {CART_ACTION_SLEEP, CART_ACTION_POWER_OFF}},
    {PAPER_KEY_PAGE_PREV, "上一页键", CART_KEYS_KEYBOARD, CAN_HOLD, {CART_KEY_PREV, NOTHING}},
    {PAPER_KEY_PAGE_NEXT, "下一页键", CART_KEYS_KEYBOARD, CAN_HOLD, {CART_KEY_NEXT, NOTHING}},
    {PAPER_KEY_BACK, "返回键", CART_KEYS_KEYBOARD, CAN_HOLD, {CART_KEY_BACK, CART_ACTION_HOME}},
    {PAPER_KEY_CONFIRM, "确定键", CART_KEYS_KEYBOARD, CAN_HOLD, {CART_KEY_SELECT, NOTHING}},
    {PAPER_KEY_HOME, "桌面键", CART_KEYS_KEYBOARD, CAN_HOLD, {CART_ACTION_HOME, NOTHING}}
};

static const mod_keys_scene_t scenes[] = {
    {"reading", PAPER_KEY_VOLUME_UP, {CART_KEY_PREV, CART_ACTION_VOLUME_UP}},
    {"reading", PAPER_KEY_VOLUME_DOWN, {CART_KEY_NEXT, CART_ACTION_VOLUME_DOWN}}
};

const mod_keys_device_t paper_keys = {.key = keys, .count = LENGTH(keys), .scene = scenes, .scenes = LENGTH(scenes)};

/* As in the firmware these devices came with, which never drove the motor harder for a key. */
const paper_buzz_t paper_buzz[PAPER_BUZZES] = {{0u, 0u}, {1u, 35u}, {1u, 50u}, {1u, 70u}};

uint32_t paper_keys_missing(uint32_t has)
{
    uint32_t missing = 0u;
    for (uint32_t i = 0u; i < LENGTH(keys); ++i) {
        if ((has >> keys[i].id & 1u) == 0u) missing |= 1u << i;
    }
    return missing;
}
