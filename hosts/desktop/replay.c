#include "replay.h"

#include "paper_keys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    replay_t *r;
    desk_t   *d;
    uint64_t  mark;
    bool      marked;
    uint32_t  drawn;  /* pictures when counting began */
    char      why[200];
} run_t;

uint64_t replay_now(void *replay) { return ((replay_t *)replay)->now_us; }

void replay_init(replay_t *r)
{
    r->now_us = 1000000u;
    cart_sim_pcm_init(&r->pcm, replay_now, r);
}

/* Returns when the next thing is due. */
static uint32_t settle(run_t *x)
{
    uint32_t wait = 0u;
    for (uint32_t i = 0u; i < 10000u; ++i) {
        wait = desk_step(x->d);
        if (wait != 0u) return wait;
    }
    (void)snprintf(x->why, sizeof(x->why), "the host never comes to rest");
    return DESK_IDLE;
}

static void pass(run_t *x, uint32_t ms)
{
    const uint64_t end = x->r->now_us + (uint64_t)ms * 1000u;
    while (x->r->now_us < end && x->why[0] == '\0') {
        const uint64_t wait = (uint64_t)settle(x) * 1000u;
        x->r->now_us += wait < end - x->r->now_us ? wait : end - x->r->now_us;
    }
    (void)settle(x);
}

static uint64_t picture(const desk_t *d)
{
    uint64_t h = 14695981039346656037u;
    for (size_t i = 0u; i < (size_t)d->panel.stride * d->panel.height; ++i) {
        h = (h ^ d->panel.pixels[i]) * 1099511628211u;
    }
    return h;
}

static bool fail(run_t *x, const char *what, const char *detail)
{
    if (x->why[0] == '\0') (void)snprintf(x->why, sizeof(x->why), "%s%s", what, detail);
    return false;
}

static bool place(run_t *x, const char *arg, int32_t *px, int32_t *py)
{
    char *end = NULL;
    const long a = strtol(arg, &end, 10);
    if (end != arg && *end == ' ') {
        const char *second = end + 1;
        const long b = strtol(second, &end, 10);
        if (end != second && *end == '\0') {
            *px = (int32_t)a;
            *py = (int32_t)b;
            return true;
        }
    }
    return cart_ui_lvgl_find(x->d->ui, arg, px, py) || fail(x, "not on the screen: ", arg);
}

static bool press(run_t *x, const char *arg, uint32_t ms)
{
    int32_t px = 0, py = 0;
    if (!place(x, arg, &px, &py)) return false;
    cart_ui_lvgl_pointer(x->d->ui, px, py, true);
    pass(x, ms);
    cart_ui_lvgl_pointer(x->d->ui, px, py, false);
    return true;
}

/* One finger, step by step: down, somewhere else, up. */
static bool finger(run_t *x, const char *arg, bool down)
{
    int32_t px = 0, py = 0;
    if (!place(x, arg, &px, &py)) return false;
    cart_ui_lvgl_pointer(x->d->ui, px, py, true);
    pass(x, 20u);
    if (!down) cart_ui_lvgl_pointer(x->d->ui, px, py, false);
    return true;
}

static bool swipe(run_t *x, const char *arg)
{
    static const struct { const char *name; int dx, dy; } way[] = {
        {"left", -1, 0}, {"right", 1, 0}, {"up", 0, -1}, {"down", 0, 1}
    };
    for (uint32_t i = 0u; i < 4u; ++i) {
        if (strcmp(arg, way[i].name) != 0) continue;
        const int32_t w = x->d->panel.width, h = x->d->panel.height;
        for (int32_t step = -2; step <= 2; ++step) {
            cart_ui_lvgl_pointer(x->d->ui, w / 2 + way[i].dx * step * w / 8, h / 2 + way[i].dy * step * h / 8, true);
            pass(x, 20u);
        }
        cart_ui_lvgl_pointer(x->d->ui, w / 2 + way[i].dx * w / 4, h / 2 + way[i].dy * h / 4, false);
        return true;
    }
    return fail(x, "no such direction: ", arg);
}

static int pick(const char *arg, const char *const *names, int count)
{
    for (int i = 0; i < count; ++i) {
        if (strcmp(arg, names[i]) == 0) return i;
    }
    return -1;
}

static bool key(run_t *x, const char *arg)
{
    static const char *const names[] = {"back", "menu", "select", "prev", "next", "home",
                                        "up", "down", "left", "right", "volume-up", "volume-down",
                                        "brighter", "dimmer", "3", "4", "5", "6", "7"};
    static const uint32_t keys[] = {
        CART_KEY_BACK, CART_KEY_MENU, CART_KEY_SELECT, CART_KEY_PREV, CART_KEY_NEXT, DESK_KEY_HOME,
        CART_KEY_UP, CART_KEY_DOWN, CART_KEY_LEFT, CART_KEY_RIGHT,
        DESK_KEY_VOLUME_UP, DESK_KEY_VOLUME_DOWN, DESK_KEY_BRIGHTER, DESK_KEY_DIMMER,
        DESK_KEY_SOFT, DESK_KEY_SOFT + 1, DESK_KEY_SOFT + 2, DESK_KEY_SOFT + 3, DESK_KEY_SOFT + 4
    };
    const int i = pick(arg, names, (int)(sizeof(keys) / sizeof(keys[0])));
    if (i < 0) return fail(x, "no such key: ", arg);
    desk_key(x->d, keys[i]);
    return true;
}

/* A key of the device, for some milliseconds: "press middle 800". */
static bool press_key(run_t *x, const char *arg)
{
    static const char *const names[] = {"left", "middle", "right", "volume-up", "volume-down", "boot"};
    static const uint16_t keys[] = {PAPER_KEY_COVER_PREV, PAPER_KEY_COVER_HOME, PAPER_KEY_COVER_NEXT,
                                    PAPER_KEY_VOLUME_UP, PAPER_KEY_VOLUME_DOWN, PAPER_KEY_BOOT};
    char name[16];
    const size_t n = strcspn(arg, " ");
    (void)snprintf(name, sizeof(name), "%.*s", (int)(n < sizeof(name) ? n : 0u), arg);
    const int i = pick(name, names, (int)(sizeof(keys) / sizeof(keys[0])));
    if (i < 0 || x->d->cfg.keys != &paper_keys) return fail(x, "this device has no such key: ", arg);
    const unsigned long ms = arg[n] == ' ' ? strtoul(arg + n + 1u, NULL, 10) : 60u;
    mod_keys_down(x->d->keys, keys[i], 0u);
    pass(x, (uint32_t)ms);
    mod_keys_up(x->d->keys, keys[i], 0u);
    return true;
}

/* The most the whole host ever had from the heap, in KiB. */
static bool memory(run_t *x, const char *arg)
{
    const uint32_t kib = (uint32_t)((desk_peak_bytes(x->d) + 1023u) / 1024u);
    char *end = NULL;
    const unsigned long limit = strtoul(arg, &end, 10);
    if (end == arg || *end != '\0') return fail(x, "not a size: ", arg);
    (void)fprintf(stderr, "cartos-host: %u KiB at most\n", kib);
    return kib <= limit || fail(x, "too much memory", "");
}

/* So often since the last time, and for so many milliseconds: "buzzes 2 50". */
static bool buzzes(run_t *x, const char *arg)
{
    char have[24];
    const uint32_t n = x->d->buzzes;
    (void)snprintf(have, sizeof(have), n != 0u ? "%u %u" : "%u", (unsigned)n, (unsigned)x->d->buzz_ms);
    x->d->buzzes = 0u;
    return strcmp(have, arg) == 0 || fail(x, "the motor ran: ", have);
}

static bool audio(run_t *x, const char *arg)
{
    static const char *const names[] = {"idle", "loading", "playing", "paused", "ended", "error"};
    cart_audio_state_t s;
    if (!desk_audio(x->d, &s)) return fail(x, "no answer from the player", "");
    return s.status == pick(arg, names, 6) || fail(x, "the player is ", names[s.status]);
}

static bool computer(run_t *x, const char *arg)
{
    static const char *const names[] = {"no-card", "ours", "waiting", "lent", "ejected", "failed"};
    const int i = pick(arg, names, 6);
    if (i < 0) return fail(x, "no such state of the card: ", arg);
    desk_computer(x->d, (cart_disk_state_t)i);
    return (int)x->d->disk_state == i || fail(x, "the card is not lent", "");
}

static bool battery(run_t *x, const char *arg)
{
    cart_power_state_t s;
    if (!x->d->cfg.battery || !desk_battery_parse(arg, &s)) return fail(x, "not a battery: ", arg);
    desk_battery(x->d, s);
    pass(x, MOD_POWER_LOOK_MS);
    return true;
}

static const char *stop_name(cart_stop_reason_t stop)
{
    static const char *const names[] = {"running", "exited", "preflight", "load", "fault", "fallback", "shutdown"};
    return names[stop];
}

static bool inspect(run_t *x, const char *cmd, const char *arg, bool *known)
{
    *known = true;
    if (strcmp(cmd, "shot") == 0) {
        return cart_soft_panel_save_png(&x->d->panel, arg) == CART_OK || fail(x, "cannot write ", arg);
    }
    if (strcmp(cmd, "see") == 0) {
        return cart_ui_lvgl_find(x->d->ui, arg, NULL, NULL) || fail(x, "not on the screen: ", arg);
    }
    if (strcmp(cmd, "miss") == 0) {
        return !cart_ui_lvgl_find(x->d->ui, arg, NULL, NULL) || fail(x, "on the screen: ", arg);
    }
    if (strcmp(cmd, "focus") == 0) {
        return cart_ui_lvgl_focused(x->d->ui, arg) || fail(x, "the focus is not on ", arg);
    }
    if (strcmp(cmd, "memory") == 0) return memory(x, arg);
    if (strcmp(cmd, "stopped") == 0) {
        return strcmp(arg, stop_name(x->d->stop)) == 0 || fail(x, "the host is ", stop_name(x->d->stop));
    }
    *known = false;
    return true;
}

static bool command(run_t *x, const char *cmd, const char *arg)
{
    bool known = false;
    if (!inspect(x, cmd, arg, &known) || known) return known && x->why[0] == '\0';
    if (x->d->stop != CART_STOP_NONE) return fail(x, "the host has stopped: ", stop_name(x->d->stop));

    if (strcmp(cmd, "tap") == 0) return press(x, arg, 20u);
    if (strcmp(cmd, "hold") == 0) return press(x, arg, 800u);
    if (strcmp(cmd, "finger") == 0) return finger(x, arg, true);
    if (strcmp(cmd, "lift") == 0) return finger(x, arg, false);
    if (strcmp(cmd, "swipe") == 0) return swipe(x, arg);
    if (strcmp(cmd, "key") == 0) return key(x, arg);
    if (strcmp(cmd, "press") == 0) return press_key(x, arg);
    if (strcmp(cmd, "buzzes") == 0) return buzzes(x, arg);
    if (strcmp(cmd, "audio") == 0) return audio(x, arg);
    if (strcmp(cmd, "battery") == 0) return battery(x, arg);
    if (strcmp(cmd, "computer") == 0) return computer(x, arg);
    if (strcmp(cmd, "app") == 0) {
        return strcmp(desk_foreground(x->d), arg) == 0 || fail(x, "in front is ", desk_foreground(x->d));
    }
    if (strcmp(cmd, "wait") == 0) {
        char *end = NULL;
        const unsigned long ms = strtoul(arg, &end, 10);
        if (end == arg || *end != '\0' || ms > 86400000u) return fail(x, "not a time: ", arg);
        pass(x, (uint32_t)ms);
        return true;
    }
    if (strcmp(cmd, "mark") == 0) {
        x->mark = picture(x->d);
        x->marked = true;
        return true;
    }
    if (strcmp(cmd, "count") == 0) {
        x->drawn = x->d->panel.frames;
        return true;
    }
    if (strcmp(cmd, "drawn") == 0) {
        char have[12];
        (void)snprintf(have, sizeof(have), "%u", (unsigned)(x->d->panel.frames - x->drawn));
        return strcmp(have, arg) == 0 || fail(x, "pictures drawn: ", have);
    }
    if (strcmp(cmd, "same") == 0 || strcmp(cmd, "changed") == 0) {
        if (!x->marked) return fail(x, "nothing was marked", "");
        const bool same = picture(x->d) == x->mark;
        return same == (cmd[0] == 's') || fail(x, same ? "the picture is the same" : "the picture has changed", "");
    }
    if (strcmp(cmd, "no-gaps") == 0) {
        return (atomic_load(&x->r->pcm.gaps) == 0u && atomic_load(&x->r->pcm.frames) != 0u) ||
               fail(x, "the sound was interrupted, or there was none", "");
    }
    return fail(x, "no such command: ", cmd);
}

bool replay_run(replay_t *r, desk_t *d, const char *path)
{
    run_t x = {.r = r, .d = d};
    FILE *f = fopen(path, "r");
    if (!f) {
        (void)fprintf(stderr, "cartos-host: cannot read script %s\n", path);
        return false;
    }
    char line[256];
    (void)settle(&x);
    for (uint32_t n = 1u; x.why[0] == '\0' && fgets(line, sizeof(line), f); ++n) {
        size_t len = strcspn(line, "\r\n");
        if (line[len] == '\0' && !feof(f)) (void)fail(&x, "line too long", "");
        while (len != 0u && line[len - 1u] == ' ') --len;
        line[len] = '\0';
        char *cmd = line + strspn(line, " ");
        if (*cmd != '\0' && *cmd != '#' && x.why[0] == '\0') {
            char *arg = cmd + strcspn(cmd, " ");
            if (*arg != '\0') {
                *arg++ = '\0';
                arg += strspn(arg, " ");
            }
            if (command(&x, cmd, arg)) (void)settle(&x);
        }
        if (x.why[0] != '\0') (void)fprintf(stderr, "%s:%u: %s\n", path, n, x.why);
    }
    (void)fclose(f);
    return x.why[0] == '\0';
}
