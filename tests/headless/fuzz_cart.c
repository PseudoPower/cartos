/* Broken .cart files through preflight, loading and a few steps in the VM. Run
 * under the sanitizers. Most mutations repair the checksums afterwards, or
 * nothing past the first check would ever see them.
 * Usage: fuzz_cart [iterations [seed]] */
#include "cart_build.h"
#include "cart_guest.h"
#include "cart_loader.h"
#include "rv32vm_runner.h"

#include <stdio.h>
#include <stdlib.h>

#define CAP 2048u

static uint32_t rng;
static uint32_t rnd(uint32_t n)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return n ? rng % n : rng;
}

static uint8_t *image; /* exactly as long as the file */
static uint32_t image_len;
static uint32_t live;
static uint64_t ticks;

static void *get(void *ctx, size_t n) { (void)ctx; ++live; return n > 1u << 20 ? (--live, NULL) : malloc(n); }
static void put(void *ctx, void *p) { (void)ctx; --live; free(p); }
static uint64_t now(void *ctx) { (void)ctx; return ++ticks; }
static cart_err_t f_open(void *ctx, const char *uri, size_t len, void **file, uint64_t *size)
{
    (void)ctx; (void)uri; (void)len;
    *file = &image;
    *size = image_len;
    return CART_OK;
}
static cart_err_t f_read(void *ctx, void *file, uint64_t at, void *dst, size_t n)
{
    (void)ctx; (void)file;
    assert(at + n <= image_len);
    if (n) memcpy(dst, image + at, n);
    return CART_OK;
}
static void f_close(void *ctx, void *file) { (void)ctx; (void)file; }
static bool mapped;
static cart_err_t find(void *ctx, const char *id, cart_location_t *out)
{
    (void)ctx;
    out->uri = id;
    if (mapped) {
        out->mapped = image;
        out->mapped_bytes = image_len;
    }
    return CART_OK;
}

/* A host that reads all it is given and writes all it may. */
static uint32_t touched, calls;
static void touch(const void *p, size_t n)
{
    for (size_t i = 0u; i < n; ++i) touched += ((const uint8_t *)p)[i];
}
static cart_err_t answer(void) { ++calls; return (cart_err_t)-(int)rnd(12u); }
static cart_err_t h_bind(cart_host_t *h, const char *name, uint16_t ver, uint16_t *out)
{
    (void)h; (void)ver;
    for (size_t i = 0u; i < CART_SVC_NAME_MAX && name[i]; ++i) ++touched;
    *out = 1u;
    return answer();
}
static cart_err_t h_call(cart_host_t *h, uint16_t svc, uint16_t op, const uint8_t *req, size_t n,
                         uint8_t *resp, size_t *io)
{
    (void)h; (void)svc; (void)op;
    touch(req, n);
    if (io && *io) memset(resp, (int)rnd(256u), *io);
    return answer();
}
static cart_err_t h_start(cart_host_t *h, uint16_t svc, uint16_t op, const uint8_t *req, size_t n, uint32_t *out)
{
    (void)h; (void)svc; (void)op;
    touch(req, n);
    *out = rnd(0u);
    return answer();
}
static cart_err_t h_drop(cart_host_t *h, cart_handle_t x) { (void)h; (void)x; return answer(); }
static cart_err_t h_blob(cart_host_t *h, cart_handle_t x, uint32_t at, uint8_t *dst, size_t *io, uint32_t *total)
{
    (void)h; (void)x; (void)at;
    if (*io) memset(dst, (int)rnd(256u), *io);
    if (total) *total = rnd(0u);
    return answer();
}
static cart_err_t h_launch(cart_host_t *h, const char *id, const uint8_t *args, size_t n)
{
    (void)h;
    for (size_t i = 0u; i < CART_APP_ID_MAX && id[i]; ++i) ++touched;
    touch(args, n);
    return answer();
}
static void h_log(cart_host_t *h, int level, const char *msg, size_t n) { (void)h; (void)level; touch(msg, n); ++calls; }

static uint32_t passed[4]; /* preflight, loaded, host calls made, finished */

static void run(void)
{
    static const cart_guest_ops_t ops = {h_bind, h_call, h_start, h_drop, h_blob, h_launch, h_log};
    static const cart_event_t ev = {.type = CART_EV_KEY};
    static cart_manifest_t m;
    static cart_loader_t loader;
    static cart_rv32vm_runner_t vm;
    static cart_loader_cfg_t cfg = {
        .sys = {.alloc_fn = get, .free_fn = put, .now_us = now},
        .files = {.open = f_open, .read_at = f_read, .close = f_close}, .find = find
    };
    cfg.isa_flags = cart_rv32vm_isa_flags();
    cart_loader_init(&loader, &cfg);
    cart_rv32vm_runner_init(&vm, &cfg.sys);
    const cart_app_loader_t l = cart_loader_interface(&loader);
    const cart_runner_t r = cart_rv32vm_runner_interface(&vm);
    bool xip;
    cart_err_t err;
    const uint8_t *buf = NULL;
    size_t len = 0u;
    cart_load_status_t st = CART_LOAD_ERROR;

    /* The runner has to hold on its own, whatever the loader lets through. */
    if (r.load(r.ctx, image, image_len) == CART_OK) r.unload(r.ctx);

    assert(l.begin_inspect(l.ctx, "app", 1u) == CART_OK);
    if (l.poll_inspect(l.ctx, 1u, &m, &xip, &err) == CART_LOAD_READY) {
        ++passed[0];
        assert(m.arch == CART_ARCH_RV32IM && xip == mapped && (m.image_bytes == 0u) == mapped);
        if (l.begin_load_body(l.ctx, 1u) == CART_OK) {
            do {
                st = l.poll_load_body(l.ctx, 1u, &buf, &len, &err);
            } while (st == CART_LOAD_PENDING);
        }
    }
    if (st == CART_LOAD_READY && r.load(r.ctx, buf, len) == CART_OK) {
        ++passed[1];
        const uint32_t before = calls;
        cart_step_status_t s = r.step(r.ctx, NULL, &ops, &ev, rnd(64u), 0u);
        for (uint32_t i = 0u; i < 4u && s == CART_STEP_BUDGET_HIT; ++i) {
            s = r.step(r.ctx, NULL, &ops, NULL, rnd(600u), ticks + 3u);
        }
        passed[2] += calls != before;
        passed[3] += s == CART_STEP_WAITING || s == CART_STEP_EXITED;
        r.unload(r.ctx);
    }
    l.release_load(l.ctx, 1u, st == CART_LOAD_READY ? buf : NULL);
    assert(cart_loader_live(&loader) == 0u && live == 0u);
}

/* Random host calls: arguments that mostly fit the call, then the ecall. */
static uint32_t make_code(uint32_t *code, uint32_t words)
{
    uint32_t n = 0u;
    while (n + 20u < words) {
        /* p = pointer, n = number, by call; 8 does not exist */
        static const char kinds[9][7] = {"nnnnnn", "pnpnnn", "nnpnpp", "nnpnpn", "nnnnnn",
                                         "nnpppn", "ppnnnn", "npnnnn", "nnnnnn"};
        const uint32_t which = rnd(9u);
        for (uint32_t a = 10u; a < 16u; ++a) {
            static const uint32_t bases[] = {0x20000u, 0x20000u, 0x20000u, 0x10000u, 0x10000u,
                                             0u, 0x20001u, 0x0FFFFu, 0xFFFFFu};
            const uint32_t small = rnd(3u) ? rnd(64u) : rnd(4096u); /* negative from 2048 on */
            const bool number = (kinds[which][a - 10u] == 'n') == (rnd(16u) != 0u);
            code[n++] = bases[rnd(rnd(4u) ? 5u : 9u)] << 12 | a << 7 | 0x37u; /* lui a, base */
            code[n++] = small << 20 | (number ? 0u : a) << 15 | a << 7 | 0x13u; /* addi */
        }
        code[n++] = which << 20 | 17u << 7 | 0x13u; /* li a7, which */
        code[n++] = 0x73u;
        if (!rnd(4u)) code[n++] = rnd(0u); /* anything at all */
    }
    return n;
}

static uint32_t make_image(uint8_t *out)
{
    static uint8_t manifest[256];
    static uint32_t code[128];
    static const uint8_t data[16] = {1, 2, 3};
    memset(out, 0, CAP);
    size_t n = cart_tlv_minimal(manifest, "app");
    n = cart_tlv(manifest, n, 3u, "1.0", 3u);
    n = cart_tlv(manifest, n, 7u, "\1\0ui.tree", 9u);
    n = cart_tlv(manifest, n, (uint16_t)(0x8000u | rnd(9u)), data, rnd(16u));
    const cart_build_section_t s[] = {
        {1u, 0u, manifest, (uint32_t)n}, {2u, 0u, (const uint8_t *)code, 4u * make_code(code, 128u)},
        {3u, 0u, data, 1u + rnd(16u)}, {4u, 0u, data, rnd(8u)}
    };
    const uint32_t count = 2u + rnd(3u);
    return cart_build(out, CAP, s, count);
}

static void mutate(uint8_t *p, uint32_t *len)
{
    static const uint32_t odd[] = {0u, 1u, 3u, 4u, 15u, 16u, 96u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFF0u,
                                   0xFFFFFFFCu, 0xFFFFFFFFu, 0x10000000u, 0x10000001u, 0x20000000u};
    const uint32_t head = *len < 192u ? *len : 192u;
    switch (rnd(6u)) {
    case 0u: p[rnd(*len)] ^= (uint8_t)(1u << rnd(8u)); break;
    case 1u: cart_put32(p + 4u * rnd(head / 4u), odd[rnd(15u)]); break;
    case 2u: /* nudge a header or table field */
        {
            uint8_t *f = p + 4u * rnd(head / 4u);
            cart_put32(f, cart_get32(f) + rnd(9u) - 4u);
        }
        break;
    case 3u: *len = 1u + rnd(*len); break;
    case 4u: p[64u + rnd(*len - 64u)] = (uint8_t)rnd(0u); break;
    default: cart_put16(p + 2u * rnd(head / 2u), rnd(6u)); break;
    }
}

int main(int argc, char **argv)
{
    const uint32_t iterations = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 0) : 30000u;
    rng = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 0) | 1u : 0x2026u;
    static uint8_t work[CAP + 8u];
    for (uint32_t i = 0u; i < iterations; ++i) {
        uint32_t len = make_image(work);
        const uint32_t changes = rnd(4u);
        for (uint32_t c = 0u; c < changes; ++c) {
            if (len > 192u) mutate(work, &len);
        }
        if (rnd(8u) && len >= CART_IMAGE_HEADER) cart_seal(work, len, rnd(8u) != 0u);
        mapped = rnd(2u) != 0u;
        image = (uint8_t *)malloc(len);
        assert(image);
        memcpy(image, work, len);
        image_len = len;
        run();
        free(image);
    }
    printf("%u files: %u passed preflight, %u loaded, %u reached the host, %u finished\n", iterations,
           passed[0], passed[1], passed[2], passed[3]);
    assert(iterations < 1000u || (passed[0] > iterations / 4u && passed[1] > iterations / 5u &&
                                  passed[2] > iterations / 10u && passed[0] < iterations));
    return 0;
}
