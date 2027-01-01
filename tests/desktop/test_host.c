/* Every exit code of cartos-host, and the desktop among applications that
 * cannot run, crash or are not there. */
#include "apps/app_bad.h"
#include "host_main.h"
#include "launcher_manifest.h"
#if CARTOS_WITH_VM
#include "cart_build.h"
#include "cart_loader.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#undef NDEBUG
#include <assert.h>

extern const cart_app_entry_t app_desktop;

static const cart_manifest_t m_crash = {.id = "crash", .abi_ver = 1u, .arch = CART_ARCH_NATIVE, .ram_bytes = 1024u};
static const cart_manifest_t m_quits = {.id = "quits", .abi_ver = 1u, .arch = CART_ARCH_NATIVE, .ram_bytes = 1024u};
static const cart_manifest_t m_huge = {
    .id = "huge", .abi_ver = 1u, .arch = CART_ARCH_NATIVE, .ram_bytes = APP_HUGE_BYTES
};
static const cart_manifest_t m_needy = {
    .id = "needy", .abi_ver = 1u, .arch = CART_ARCH_NATIVE, .ram_bytes = 1024u, .req_count = 2u,
    .requires_svc = {{"ui.tree", 1u}, {"http", 1u}}
};
static const cart_static_app_t apps[] = {
    {"launcher", "Desktop", &launcher_manifest, &app_desktop, false},
    {"crash", "Crash", &m_crash, &app_crash, true},
    {"quits", "Quits", &m_quits, &app_quits, true},
    {"huge", "Huge", &m_huge, &app_huge, true},
    {"needy", "Needy", &m_needy, &app_quits, true}
};
static const cart_registry_t registry = {apps, 5u};

static char script[] = "/tmp/cartos-script-XXXXXX";

static int run(const char *home, const char *const *args)
{
    char *argv[16] = {(char *)(uintptr_t)"cartos-host"};
    int argc = 1;
    while (args[argc - 1]) {
        argv[argc] = (char *)(uintptr_t)args[argc - 1];
        ++argc;
    }
    const host_product_t product = {
        .apps = &registry, .home = home, .reader = "inkbook_reader", .max_alloc = APP_HUGE_BYTES / 2u
    };
    return cartos_host_main(argc, argv, &product);
}

static int replay(const char *home, const char *app, const char *text)
{
    FILE *f = fopen(script, "w");
    assert(f && fputs(text, f) >= 0 && fclose(f) == 0);
    const char *const single[] = {"--app", app, "--font", "none", "--headless-replay", script, NULL};
    const char *const launcher[] = {"--launcher", "--font", "none", "--headless-replay", script, NULL};
    return run(home, app ? single : launcher);
}

static void test_command_line(void)
{
    static const char *const wrong[][5] = {
        {NULL}, {"--nonsense", NULL}, {"--app", NULL}, {"--launcher", "--app", "quits", NULL},
        {"--size", "0x10", "--launcher", NULL}, {"--format", "i2", "--launcher", NULL},
        {"services", "--library", "/nowhere", NULL},
        {"--app", "quits", "--", "0123456789012345678901234567890123456789012345678901234567890123456789", NULL}
    };
    for (size_t i = 0u; i < sizeof(wrong) / sizeof(wrong[0]); ++i) assert(run("launcher", wrong[i]) == EXIT_USAGE);
    static const struct { const char *args[3]; int code; } looks[] = {
        {{"services"}, EXIT_FINE}, {{"inspect", "needy"}, EXIT_FINE}, {{"inspect", "nobody"}, EXIT_PREFLIGHT},
        {{"check", "quits"}, EXIT_FINE}, {{"check", "needy"}, EXIT_PREFLIGHT}, {{"check", "nobody"}, EXIT_PREFLIGHT}
    };
    for (size_t i = 0u; i < sizeof(looks) / sizeof(looks[0]); ++i) {
        assert(run("launcher", looks[i].args) == looks[i].code);
    }
}

#if CARTOS_WITH_VM
static void test_chunked_file(void)
{
    /* Three polls. Nothing else will wake the host between reads. */
    static uint8_t code[2u * CART_LOADER_CHUNK], image[sizeof(code) + 512u];
    uint8_t tlv[64];
    const uint32_t len = (uint32_t)cart_tlv_minimal(tlv, "chunked");
    cart_put32(code, 0x00000893u); /* li a7, CALL_RETURN */
    cart_put32(code + 4, 0x00200513u); /* li a0, CART_APP_EXIT */
    cart_put32(code + 8, 0x00000073u); /* ecall */
    const cart_build_section_t parts[] = {{1u, 0u, tlv, len}, {2u, 0u, code, sizeof(code)}};
    const uint32_t bytes = cart_build(image, sizeof(image), parts, 2u);
    char path[] = "/tmp/cartos-chunked-XXXXXX";
    const int fd = mkstemp(path);
    assert(fd >= 0 && write(fd, image, bytes) == (ssize_t)bytes && close(fd) == 0);
    assert(replay("launcher", path, "stopped exited\n") == EXIT_FINE);
    image[bytes - 1u] ^= 1u;
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(image, 1u, bytes, f) == bytes && fclose(f) == 0);
    assert(replay("launcher", path, "stopped load\n") == EXIT_LOAD);
    assert(unlink(path) == 0);
}
#endif

static void test_single(void)
{
#ifdef MUSIC_CART
    const char *const check[] = {"check", MUSIC_CART, NULL};
    const char *const broken[] = {"inspect", script, NULL};
    const char *const absent[] = {"check", "no-such-file.cart", NULL};
    assert(run("launcher", check) == EXIT_FINE);
    assert(run("launcher", broken) == EXIT_PREFLIGHT);
    assert(run("launcher", absent) == EXIT_PREFLIGHT);
    assert(replay("launcher", script, "not an image\n") == EXIT_LOAD);
    assert(replay("launcher", MUSIC_CART, "app music\nkey back\nstopped exited\n") == EXIT_FINE);
#endif
    assert(replay("launcher", "quits", "stopped exited\n") == EXIT_FINE);
    assert(replay("launcher", "needy", "stopped preflight\n") == EXIT_PREFLIGHT);
    assert(replay("launcher", "nobody", "stopped preflight\n") == EXIT_PREFLIGHT);
    assert(replay("launcher", "huge", "stopped load\n") == EXIT_LOAD);
    assert(replay("launcher", "crash", "stopped fault\n") == EXIT_FAULT);
}

static void test_desktop(void)
{
    assert(replay("launcher", NULL, "app launcher\nsee Crash\nsee 缺少服务 http v1\n"
                                    "tap Needy\napp launcher\nmiss 知道了\n"   /* disabled */
                                    "tap Quits\napp launcher\n"
                                    "tap Crash\napp launcher\n"
                                    "tap Huge\napp launcher\n"
                                    "tap 继续阅读\nsee 没有安装\ntap 知道了\nmiss 没有安装\n") == EXIT_FINE);
    assert(replay("crash", NULL, "stopped fallback\nsee 桌面无法运行\n") == EXIT_NO_DESKTOP);
    assert(replay("needy", NULL, "stopped fallback\n") == EXIT_NO_DESKTOP);
}

static void test_scripts(void)
{
    static const char *const bad[] = {
        "jump\n", "see nothing like it\n", "miss Crash\n", "app crash\n", "same\n", "wait long\n", "no-gaps\n",
        "audio playing\n", "key any\n", "swipe about\n", "stopped fault\n"
    };
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        assert(replay("launcher", NULL, bad[i]) == EXIT_REPLAY);
    }
    assert(replay("launcher", "quits", "key back\n") == EXIT_REPLAY); /* too late */
    const char *const gone[] = {"--launcher", "--font", "none", "--headless-replay", "/nowhere", NULL};
    assert(run("launcher", gone) == EXIT_REPLAY);
}

int main(void)
{
    const int fd = mkstemp(script);
    assert(fd >= 0 && close(fd) == 0);
    test_command_line();
#if CARTOS_WITH_VM
    test_chunked_file();
#endif
    test_single();
    test_desktop();
    test_scripts();
    assert(unlink(script) == 0);
    return 0;
}
