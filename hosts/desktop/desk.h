#ifndef CARTOS_DESK_H
#define CARTOS_DESK_H

/* A whole CartOS device in one process: built-in applications, LVGL on a panel
 * in memory, books, sound. A window, a script or a test stands in front of it
 * and supplies input, time and sound output. */
#include "cart_audio_v1.h"
#include "cart_font.h"
#include "cart_pcm.h"
#include "cart_posix.h"
#include "cart_profile.h"
#include "cart_source.h"
#if CARTOS_WITH_VM
#include "rv32vm_runner.h"
#endif
#ifndef CARTOS_WITH_WEREAD
#define CARTOS_WITH_WEREAD 0
#endif
#if CARTOS_WITH_WEREAD
#include "mod_weread.h"
#endif
#include "cart_soft_panel.h"
#include "cart_ui_lvgl.h"
#include "mod_audio.h"
#include "mod_disk.h"
#include "pretend_wifi.h"
#include "mod_files.h"
#include "mod_keys.h"
#include "mod_power.h"
#include "mod_settings.h"
#include "mod_timer.h"
#include "mod_ibreader.h"
#include "native_runner.h"
#include "static_loader.h"

#include <stdatomic.h>

#define DESK_IDLE UINT32_MAX
#define DESK_SERVICES 10u
#define DESK_MAX_CARTS 64u
#define DESK_WORKERS 3u

/* Next to CART_KEY_*. */
enum { DESK_KEY_HOME = CART_ACTION_HOME, DESK_KEY_VOLUME_UP = CART_ACTION_VOLUME_UP,
       DESK_KEY_VOLUME_DOWN = CART_ACTION_VOLUME_DOWN, DESK_KEY_BRIGHTER = CART_ACTION_LIGHT_UP,
       DESK_KEY_DIMMER = CART_ACTION_LIGHT_DOWN, DESK_KEY_SOFT = CART_ACTION_SOFT };

typedef struct {
    const cart_registry_t *apps;
    const char            *home;     /* launcher mode, also the fallback; NULL = single application */
    const char            *library;  /* directory applications may read */
    bool                   untouched; /* nothing is kept there: every run is like the first */
    const char            *carts_dir;   /* optional, separate from the media library */
    const char            *single_cart; /* one filename under carts_dir, no builtins */
    uint32_t               exec_timeout_ms; /* 0 uses the build default */
    const char            *font;     /* NULL = ASCII only */
    uint16_t               width, height, dpi;
    cart_pixel_fmt_t       fmt;
    cart_pcm_api_t         pcm;
    cart_listen_t           listen;    /* of pcm, for a player */
    bool                   threads;  /* workers of their own; otherwise desk_step() does their work */
    uint64_t             (*now_us)(void *ctx); /* NULL = the real clock */
    void                 (*wake)(void *ctx);   /* any thread: call desk_step() soon */
    void                  *ctx;      /* of now_us and wake */
    bool                   small;    /* services and memory of a reading device, without audio */
    bool                   disk;     /* the card can be lent, to a computer desk_computer() plays. For tests. */
    bool                   wifi;     /* with settings, and networks that are made up */
    const mod_keys_device_t *keys;   /* of the device, NULL = none or those of a window */
    uint32_t               keys_missing;
    const char            *keys_file; /* with settings: the person can change them, kept there */
    bool                   battery;  /* pretends to have one, see desk_battery(). A computer shows its own. */
    bool                   status_bar; /* as on a device that has no other place for time and battery */
    bool                   player;   /* a pocket player: keys, a bitmap font, its memory, no books */
    cart_power_state_t     supply;   /* at the start, with battery */
#if CARTOS_WITH_WEREAD
    const wr_hal_t        *weread;   /* its network and account; NULL = no such service. Writes to the library */
    void                 (*weread_cancel)(void *ctx, bool on); /* ctx of weread */
#endif
    size_t                 max_alloc; /* larger requests fail, 0 = no limit */
} desk_cfg_t;

typedef struct desk desk_t;

/* Each part gets a lock of its own over the same counted heap. */
typedef struct {
    cart_posix_hal_t posix;
    desk_t          *desk;
    atomic_uint      live; /* allocations not freed yet */
    atomic_uint      fail; /* tests: refuse this many allocations ... */
    atomic_uint      pass; /* ... after this many */
} desk_sys_t;

enum { DESK_SYS_HOST = 0, DESK_SYS_FONT = 1, DESK_SYS_READER = 2, DESK_SYS_AUDIO = 3, DESK_SYS_WEREAD = 4, DESK_SYS_COUNT = 5 };

/* What was chosen for some applications. Nothing outlives the process. */
typedef struct {
    char id[CART_APP_ID_MAX];
    bool on;
} desk_full_t;
#define DESK_FULL 8u

struct desk {
    desk_cfg_t           cfg;
    atomic_size_t        heap, heap_peak; /* bytes of all parts */
    atomic_bool          woken;
    atomic_bool          audio_poked;
    uint64_t             audio_at;    /* without threads */
    desk_sys_t           sys[DESK_SYS_COUNT];
    const uint8_t       *font_data;
    size_t               font_size;
    cart_font_t         *font;
    cart_mem_ticket_t    font_ticket;
    cart_posix_files_t   files;
    cart_soft_panel_t    panel;
    cart_ui_lvgl_t      *ui;
    mod_ibreader_t      *reader; /* NULL in a player */
    mod_audio_t         *audio;
    mod_timer_t         *timer;
    mod_files_t         *names;
    mod_settings_t      *settings; /* in a player, with wifi or keys_file; nothing outlives the process */
    mod_disk_t           disk;
    mod_wifi_t           wifi;
    mod_keys_t          *keys;    /* NULL = none */
    uint32_t             buzzes, buzz_ms; /* of a motor: how often so far, and how long the last one */
    pretend_wifi_t       networks;
    mod_power_t          power;
    cart_power_state_t   supply;      /* pretended */
    cart_power_state_t   supply_shown;
    desk_full_t          full[DESK_FULL];
    cart_disk_state_t    disk_state;  /* what desk_computer() made of it */
    cart_worker_t        worker[DESK_WORKERS]; /* reader, audio, weread */
#if CARTOS_WITH_WEREAD
    mod_weread_t        *weread;      /* NULL = none */
    cart_service_t       weread_service;
    atomic_bool          weread_poked; /* these two without threads */
    uint64_t             weread_at;
#endif
    cart_native_runner_t runner;
    cart_static_loader_t loader;
    cart_source_t        source;
#if CARTOS_WITH_VM
    cart_posix_files_t   cart_files;
    cart_rv32vm_runner_t vm_runner;
    cart_loader_t        cart_loader;
    cart_loader_pair_t   loader_pair;
#endif
    cart_service_t       catalog;
    cart_service_t       service[DESK_SERVICES];
    uint32_t             services;
    uint32_t             missing;     /* services of the profile not built, by bit */
    cart_host_t         *host;
    cart_stop_reason_t   stop;
};

/* NULL after an explanation on stderr. */
desk_t *desk_create(const desk_cfg_t *cfg);
/* False if anything was still in use or leaked, with an explanation. */
bool desk_destroy(desk_t *d);

cart_err_t desk_start(desk_t *d, const char *app_id, const char *args);
/* One round: events, drawing and, without threads, the work behind them.
 * Returns milliseconds until the next is due, 0 for at once. */
uint32_t desk_step(desk_t *d);
/* What a key stands for: CART_KEY_* or cart_action_t. Real ones go to d->keys. */
void desk_key(desk_t *d, uint32_t key);
/* "" while none is loaded. */
const char *desk_foreground(const desk_t *d);
/* What an application would be told. */
bool desk_audio(desk_t *d, cart_audio_state_t *out);
/* "42", "42 usb", "42 charging", "100 full" or "none". */
bool desk_battery_parse(const char *text, cart_power_state_t *out);
void desk_battery(desk_t *d, cart_power_state_t state);
void desk_computer(desk_t *d, cart_disk_state_t state); /* if the card is lent */
const cart_profile_t *desk_profile(const desk_t *d);
size_t desk_peak_bytes(const desk_t *d);

#endif /* CARTOS_DESK_H */
