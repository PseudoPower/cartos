#include "host_main.h"

#include "desk.h"
#include "paper_keys.h"
#include "replay.h"
#if CARTOS_WITH_WEREAD
#include "pretend_weread.h"
#include "wr_hal_posix.h"
#endif
#if CARTOS_WITH_SDL
#include "window.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    const char *command; /* services, inspect, check or NULL */
    const char *app;
    const char *args;
    const char *replay;
    bool        keep;
    bool        launcher;
    const char *weread; /* a file, or "pretend" */
    desk_cfg_t  desk;
    char        folder[1024]; /* parent of a single book or cartridge */
} options_t;

static int usage(const char *problem, const char *detail)
{
    if (problem) (void)fprintf(stderr, "cartos-host: %s%s\n\n", problem, detail);
    (void)fputs("cartos-host --launcher | --app ID|FILE.cart [-- ARGUMENT]\n"
                "cartos-host services | inspect ID|FILE.cart | check ID|FILE.cart\n"
                "  --carts DIR       scan external .cart files (built-ins win duplicate IDs)\n"
                "  --library DIR     what applications may read, default: current directory\n"
                "  --open FILE.ikb   start with this book\n"
                "  --font FILE       TrueType or OpenType, default: a Chinese font of the system,\n"
                "                    \"none\" for ASCII only\n"
                "  --size 680x1212   --dpi 300   --format i1|i4|l8\n"
                "  --player          a pocket music player: 240x135, keys only, its memory, no books.\n"
                "                    3 to 7 the buttons below, arrows and Enter, Esc back,\n"
                "                    Tab play or pause, - and = volume\n"
                "  --headless-replay SCRIPT\n"
                "  --keep            a script may write to the library too\n"
                "  --status-bar      time, what plays and the battery above every application\n"
                "  --battery N       pretends to have a battery with N per cent, also \"N usb\",\n"
                "                    \"N charging\" and \"N full\"\n"
#if CARTOS_WITH_WEREAD
                "  --weread FILE     with WeRead, which keeps its login in this file. \"pretend\" for a\n"
                "                    made up account and server. Books go to the library\n"
#endif
                "  --wifi            with settings and made up networks; the home one has the key\n"
                "                    \"a good key!\"\n"
                "  --keys FILE       with settings and the keys of a Wuming 4.7, which the person can\n"
                "                    change; that is kept in this file. In a window the arrows left,\n"
                "                    down and right are those below the screen, - and = volume,\n"
                "                    h is BOOT\n"
                "  --disk            with both of these: an application that lends the card to\n"
                "                    a computer, which the script plays\n", problem ? stderr : stdout);
    return problem ? EXIT_USAGE : EXIT_FINE;
}

static const char *system_font(void)
{
    static const char *const known[] = {
        "/System/Library/Fonts/Hiragino Sans GB.ttc",
        "/System/Library/Fonts/STHeiti Medium.ttc",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
        "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc"
    };
    for (size_t i = 0u; i < sizeof(known) / sizeof(known[0]); ++i) {
        if (access(known[i], R_OK) == 0) return known[i];
    }
    (void)fputs("cartos-host: no Chinese font found, use --font\n", stderr);
    return NULL;
}

static bool number(const char **at, uint16_t *out, unsigned long max)
{
    char *end = NULL;
    const unsigned long v = strtoul(*at, &end, 10);
    if (end == *at || v == 0u || v > max) return false;
    *at = end;
    *out = (uint16_t)v;
    return true;
}

static bool parse_size(const char *s, desk_cfg_t *d)
{
    return number(&s, &d->width, 4096u) && *s++ == 'x' && number(&s, &d->height, 4096u) && *s == '\0';
}

static bool parse_format(const char *s, desk_cfg_t *d)
{
    if (strcmp(s, "i1") == 0) d->fmt = CART_PIX_I1;
    else if (strcmp(s, "i4") == 0) d->fmt = CART_PIX_I4;
    else if (strcmp(s, "l8") == 0) d->fmt = CART_PIX_L8;
    else return false;
    return true;
}

/* A book outside the library brings its folder along. */
static bool parse_open(options_t *o, const char *path, const host_product_t *product)
{
    o->app = product->reader;
    o->args = path;
    if (o->desk.library) return true;
    const char *slash = strrchr(path, '/');
    if (!slash) return true;
    const size_t n = slash == path ? 1u : (size_t)(slash - path);
    if (n >= sizeof(o->folder)) return false;
    memcpy(o->folder, path, n);
    o->folder[n] = '\0';
    o->desk.library = o->folder;
    o->args = slash + 1;
    return true;
}

/* EXIT_FINE or the code to leave with. */
static int parse(int argc, char **argv, const host_product_t *product, options_t *o)
{
    const char *open_path = NULL;
    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (strcmp(a, "--launcher") == 0) {
            o->launcher = true;
            continue;
        }
        if (strcmp(a, "--player") == 0 && product->player_apps) { /* options after it may change the screen */
            o->desk.player = true;
            o->desk.width = 240u;
            o->desk.height = 135u;
            o->desk.dpi = 241u;
            o->desk.fmt = CART_PIX_L8;
            continue;
        }
        if (strcmp(a, "--status-bar") == 0) {
            o->desk.status_bar = true;
            continue;
        }
        if (strcmp(a, "--keep") == 0) {
            o->keep = true;
            continue;
        }
        if (strcmp(a, "--wifi") == 0 && product->wifi_apps) {
            o->desk.wifi = true;
            continue;
        }
        if (strcmp(a, "--disk") == 0 && product->disk_apps) {
            o->desk.disk = true;
            continue;
        }
        if (strcmp(a, "services") == 0 && !o->command) {
            o->command = a;
            continue;
        }
        if (!v) return usage("incomplete or unknown: ", a);
        ++i;
        if (strcmp(a, "--") == 0) {
            o->args = v;
            if (i + 1 < argc) return usage("one argument only after --", "");
        } else if ((strcmp(a, "inspect") == 0 || strcmp(a, "check") == 0) && !o->command) {
            o->command = a;
            o->app = v;
        } else if (strcmp(a, "--app") == 0) {
            o->app = v;
        } else if (strcmp(a, "--carts") == 0) {
            o->desk.carts_dir = v;
        } else if (strcmp(a, "--library") == 0) {
            o->desk.library = v;
        } else if (strcmp(a, "--open") == 0) {
            open_path = v;
        } else if (strcmp(a, "--battery") == 0) {
            if (!desk_battery_parse(v, &o->desk.supply)) return usage("not a battery: ", v);
            o->desk.battery = true;
        } else if (strcmp(a, "--weread") == 0 && CARTOS_WITH_WEREAD && product->weread_apps) {
            o->weread = v;
        } else if (strcmp(a, "--keys") == 0 && product->wifi_apps) {
            o->desk.keys = &paper_keys;
            o->desk.keys_missing = paper_keys_missing(PAPER_KEYS_470);
            o->desk.keys_file = v;
        } else if (strcmp(a, "--font") == 0) {
            o->desk.font = v;
        } else if (strcmp(a, "--headless-replay") == 0) {
            o->replay = v;
        } else if (strcmp(a, "--size") == 0) {
            if (!parse_size(v, &o->desk)) return usage("not a size: ", v);
        } else if (strcmp(a, "--dpi") == 0) {
            if (!number(&v, &o->desk.dpi, 1200u) || *v != '\0') return usage("not a resolution: ", v);
        } else if (strcmp(a, "--format") == 0) {
            if (!parse_format(v, &o->desk)) return usage("not a format: ", v);
        } else {
            return usage("unknown: ", a);
        }
    }
    if (o->desk.disk && !(o->desk.player && o->replay)) return usage("--disk needs --player and a script", "");
    if (o->desk.wifi && (o->desk.player || o->weread)) return usage("--wifi goes with neither --player nor --weread", "");
    if (o->desk.keys_file && o->desk.player) return usage("--keys does not go with --player", "");
    if (o->weread && o->desk.player) return usage("no books with --player", "");
    if (o->weread && o->replay && !o->keep) return usage("--weread writes to the library: needs --keep", "");
    if (o->desk.player && !o->app && !o->command && !open_path) o->launcher = true;
    if (open_path) {
        if (o->desk.player) return usage("no books with --player", "");
        if (o->app || o->args || o->command) return usage("--open chooses the application itself", "");
        if (!parse_open(o, open_path, product)) return usage("path too long: ", open_path);
    } else if (o->launcher && o->app) {
        return usage("--launcher and --app exclude each other", "");
    }
    if (!o->command && !o->launcher && !o->app) return usage("nothing to start", "");
    if (o->args && strlen(o->args) > CART_LAUNCH_ARGS_MAX) return usage("more than 64 bytes: ", o->args);
    return EXIT_FINE;
}

/* ---- Looking without starting ---- */

static int list_services(const desk_t *d)
{
    (void)printf("%-10s v%u  built in\n", d->catalog.name, d->catalog.version);
    const cart_profile_t *p = desk_profile(d);
    for (uint32_t i = 0u; i < p->count; ++i) {
        const cart_profile_service_t *s = &p->services[i];
        if ((d->missing >> i & 1u) != 0u) {
            (void)printf("%-10s v%u  not in this build\n", s->name, s->version);
        } else {
            (void)printf("%-10s v%u  %u KiB per application%s%s\n", s->name, s->version,
                         s->memory.max_app_bytes / 1024u, s->memory.allow_system ? ", system" : "",
                         s->memory.allow_background ? ", background" : "");
        }
    }
    return EXIT_FINE;
}

static void list_deps(const char *title, const cart_svc_dep_t *dep, uint32_t count)
{
    for (uint32_t i = 0u; i < count; ++i) {
        (void)printf("%-10s %s v%u\n", i == 0u ? title : "", dep[i].name, dep[i].major_ver);
    }
}

static int inspect(const cart_manifest_t *m, const char *name)
{
    (void)printf("%-10s %s\n%-10s %s\n%-10s %u, %s\n%-10s %u KiB\n", "id", m->id, "name", name, "abi",
                 m->abi_ver, m->arch == CART_ARCH_NATIVE ? "native" : "rv32im", "ram", m->ram_bytes / 1024u);
    (void)printf("%-10s %u KiB, prefers %u KiB\n", "host", m->resources.host_memory_min_bytes / 1024u,
                 m->resources.host_memory_preferred_bytes / 1024u);
    list_deps("requires", m->requires_svc, m->req_count);
    list_deps("optional", m->optional_svc, m->opt_count);
    return EXIT_FINE;
}

static void print_issue(void *ctx, const cart_preflight_diag_t *g, bool optional)
{
    static const char *const names[] = {
        "ok", "cannot be loaded", "manifest invalid", "ABI version", "architecture", "RAM", "image size",
        "service missing", "service version", "service denied", "host memory"
    };
    (void)ctx;
    (void)printf("  %s: %s %s needs %u, has %u\n", optional ? "optional" : "blocker", names[g->reason],
                 g->detail_name, g->expected, g->actual);
}

static int check(const desk_t *d, const char *id)
{
    uint32_t grant = 0u;
    (void)printf("%s\n", id);
    const cart_err_t err = cart_source_check(d->host, &d->source, id, NULL, print_issue, NULL, &grant);
    if (err != CART_OK) return EXIT_PREFLIGHT;
    (void)printf("  can start with up to %u KiB of host memory\n", grant / 1024u);
    return EXIT_FINE;
}

/* ---- Running ---- */

static int exit_code(cart_stop_reason_t stop)
{
    switch (stop) {
    case CART_STOP_PREFLIGHT_FAILED: return EXIT_PREFLIGHT;
    case CART_STOP_LOAD_FAILED:      return EXIT_LOAD;
    case CART_STOP_APP_FAULT:        return EXIT_FAULT;
    case CART_STOP_FALLBACK_FAILED:  return EXIT_NO_DESKTOP;
    default:                         return EXIT_FINE; /* left, closed or still running */
    }
}

static int finish(desk_t *d, int code)
{
    if (code == EXIT_FINE) code = exit_code(d->stop);
    if (code == EXIT_PREFLIGHT) {
        const cart_preflight_diag_t *g = cart_host_last_preflight_diag(d->host);
        if (g && g->reason != CART_PF_OK) {
            (void)fprintf(stderr, "cartos-host: %s cannot start\n", g->app_id);
            print_issue(NULL, g, false);
        }
    }
    /* A leak is a defect of the host, whatever the application did. */
    return desk_destroy(d) ? code : EXIT_USAGE;
}

static int replay(const options_t *o, const char *app)
{
    replay_t r;
    replay_init(&r);
    desk_cfg_t cfg = o->desk;
    cfg.now_us = replay_now;
    cfg.ctx = &r;
    cfg.pcm = cart_sim_pcm_interface(&r.pcm);
    cfg.listen = cart_sim_pcm_listen(&r.pcm);
    desk_t *d = desk_create(&cfg);
    if (!d) return cfg.single_cart ? EXIT_LOAD : EXIT_USAGE;
    (void)desk_start(d, app, o->args); /* an error shows as a stop or the desktop */
    return finish(d, replay_run(&r, d, o->replay) ? EXIT_FINE : EXIT_REPLAY);
}

static int look(const options_t *o)
{
    replay_t r; /* nothing will be heard */
    replay_init(&r);
    desk_cfg_t cfg = o->desk;
    cfg.now_us = replay_now;
    cfg.ctx = &r;
    cfg.pcm = cart_sim_pcm_interface(&r.pcm);
    cfg.listen = cart_sim_pcm_listen(&r.pcm);
    desk_t *d = desk_create(&cfg);
    if (!d) return cfg.single_cart ? EXIT_PREFLIGHT : EXIT_USAGE;
    int code = EXIT_PREFLIGHT;
    const char *id = cfg.single_cart ? d->source.ext[0].manifest.id : o->app;
    const char *name = NULL;
    const cart_manifest_t *m = id ? cart_source_manifest(&d->source, id, &name) : NULL;
    if (strcmp(o->command, "services") == 0) code = list_services(d);
    else if (!m) (void)fprintf(stderr, "cartos-host: no application %s\n", id);
    else code = strcmp(o->command, "inspect") == 0 ? inspect(m, name) : check(d, id);
    return desk_destroy(d) ? code : EXIT_USAGE;
}

static int show(const options_t *o, const char *app)
{
#if CARTOS_WITH_SDL
    desk_cfg_t cfg = o->desk;
    cart_sdl_t *w = window_open(&cfg);
    if (!w) return EXIT_USAGE;
    cfg.threads = true;
    desk_t *d = desk_create(&cfg);
    if (!d) {
        cart_sdl_close(w);
        return cfg.single_cart ? EXIT_LOAD : EXIT_USAGE;
    }
    (void)desk_start(d, app, o->args);
    window_run(w, d);
    const int code = finish(d, EXIT_FINE);
    cart_sdl_close(w);
    return code;
#else
    (void)o;
    (void)app;
    return usage("built without a window, use --headless-replay", "");
#endif
}

static int run(options_t *o, const host_product_t *product)
{
    if (o->command) {
        o->desk.home = NULL;
        return look(o);
    }
    if (o->launcher) o->desk.home = product->home;
    const char *app = o->app ? o->app : product->home;
    return o->replay ? replay(o, app) : show(o, app);
}

#if CARTOS_WITH_WEREAD
static void cancel_real(void *real, bool on) { wr_hal_posix_set_cancelled((wr_hal_posix_t *)real, on); }
#endif

int cartos_host_main(int argc, char **argv, const host_product_t *product)
{
    options_t o = {.desk = {.width = 680u, .height = 1212u, .dpi = 300u, .fmt = CART_PIX_I4}};
    if (argc == 2 && strcmp(argv[1], "--help") == 0) return usage(NULL, "");
    const int bad = parse(argc, argv, product, &o);
    if (bad != EXIT_FINE) return bad;
    if (o.app && !o.launcher) {
        const char *slash = strrchr(o.app, '/');
        const size_t len = strlen(o.app);
        if (slash || (len >= 5u && strcmp(o.app + len - 5u, ".cart") == 0)) {
            if (o.desk.carts_dir) return usage("--carts and a single file exclude each other", "");
            o.desk.single_cart = slash ? slash + 1 : o.app;
            o.desk.carts_dir = ".";
            if (slash) {
                const size_t n = slash == o.app ? 1u : (size_t)(slash - o.app);
                if (n >= sizeof(o.folder)) return usage("path too long: ", o.app);
                memcpy(o.folder, o.app, n);
                o.folder[n] = '\0';
                o.desk.carts_dir = o.folder;
            }
        }
    }
    if (!o.desk.library) o.desk.library = ".";
    o.desk.untouched = o.replay != NULL && !o.keep;
    if (o.desk.font && strcmp(o.desk.font, "none") == 0) o.desk.font = NULL;
    else if (!o.desk.font && !o.command && !o.desk.player) o.desk.font = system_font();
    o.desk.apps = o.desk.disk ? product->disk_apps : o.desk.player ? product->player_apps
                : o.weread ? (o.desk.keys_file ? product->weread_keys_apps : product->weread_apps)
                : o.desk.wifi || o.desk.keys_file ? product->wifi_apps : product->apps;
    o.desk.max_alloc = product->max_alloc;
    if (!o.weread) return run(&o, product);
#if CARTOS_WITH_WEREAD
    static pretend_weread_t pretend;
    wr_hal_t net;
    if (strcmp(o.weread, "pretend") == 0) {
        pretend_weread_init(&pretend);
        net = pretend_weread_net(&pretend);
        o.desk.weread = &net;
        o.desk.weread_cancel = pretend_weread_cancel;
        return run(&o, product);
    }
    wr_hal_posix_t *real = wr_hal_posix_create(o.weread, false);
    if (!real) return usage("cannot use ", o.weread);
    wr_hal_posix_fill(real, &net);
    o.desk.weread = &net;
    o.desk.weread_cancel = cancel_real;
    const int code = run(&o, product);
    wr_hal_posix_destroy(real);
    return code;
#else
    return EXIT_USAGE;
#endif
}
