/* The VM runner alone: entering and resuming on_event, and every pointer an
 * application can pass. The host side is a recorder. */
#include "cart_build.h"
#include "cart_guest.h"
#include "rv32vm_runner.h"

#include <stdlib.h>

#define RO CART_GUEST_RO_BASE
#define RW CART_GUEST_RW_BASE
#define RAM 2048u
#define STACK 1024u
#define RO_SIZE 64u
enum { A0 = 10, A1, A2, A3, A4, A5, A7 = 17 };
#define ECALL     0x00000073u
#define BACK_4    0xFFDFF06Fu /* j .-4 */
#define BACK_8    0xFF9FF06Fu /* j .-8 */
#define COUNT     0x00128293u /* addi t0, t0, 1 */

static uint32_t image_words[256];
#define image ((uint8_t *)image_words)
static uint32_t image_len;
static const uint8_t initial[6] = {9, 8, 7, 6, 5, 4};

static uint64_t clock_us, clock_step;
static uint32_t allocs;
static bool     fail_alloc;
static uint64_t now(void *ctx) { (void)ctx; clock_us += clock_step; return clock_us; }
static void *get(void *ctx, size_t n)
{
    (void)ctx;
    if (fail_alloc) return NULL;
    ++allocs;
    void *p = malloc(n);
    assert(p);
    memset(p, 0xA5, n);
    return p;
}
static void put(void *ctx, void *p) { (void)ctx; --allocs; free(p); }

/* What the host saw last. */
static struct {
    uint32_t    call, calls;
    const void *p, *q;
    size_t      n, room;
    uint32_t    a, b;
    cart_err_t  ret;
    size_t      out_len;
    bool        write;
    char        text[40];
    cart_host_t *host;
} seen;
static cart_host_t *const HOST = (cart_host_t *)(void *)&seen;

static cart_err_t note(cart_host_t *h, uint32_t call)
{
    assert(h == HOST);
    seen.call = call;
    ++seen.calls;
    return seen.ret;
}
static void keep_text(const char *s, size_t max) /* Core reads no further either */
{
    memset(seen.text, 0, sizeof(seen.text));
    for (size_t i = 0u; i < max && s[i]; ++i) seen.text[i] = s[i];
}
static cart_err_t h_bind(cart_host_t *h, const char *name, uint16_t ver, uint16_t *out)
{
    seen.p = name;
    keep_text(name, CART_SVC_NAME_MAX);
    seen.a = ver;
    if (seen.write) *out = 0xBEEFu;
    return note(h, 1u);
}
static cart_err_t h_call(cart_host_t *h, uint16_t svc, uint16_t op, const uint8_t *req, size_t n,
                         uint8_t *resp, size_t *io)
{
    seen.p = req; seen.n = n; seen.q = resp; seen.a = svc; seen.b = op;
    seen.room = io ? *io : SIZE_MAX;
    if (io && seen.write) {
        if (*io) memset(resp, 0x77, *io);
        *io = seen.out_len;
    }
    return note(h, 2u);
}
static cart_err_t h_start(cart_host_t *h, uint16_t svc, uint16_t op, const uint8_t *req, size_t n, uint32_t *out)
{
    seen.p = req; seen.n = n; seen.a = svc; seen.b = op;
    if (seen.write) *out = 0xCAFEF00Du;
    return note(h, 3u);
}
static cart_err_t h_drop(cart_host_t *h, cart_handle_t x) { seen.a = x; return note(h, 4u); }
static cart_err_t h_blob(cart_host_t *h, cart_handle_t x, uint32_t at, uint8_t *dst, size_t *io, uint32_t *total)
{
    seen.a = x; seen.b = at; seen.q = dst; seen.room = *io; seen.p = total;
    if (seen.write) {
        if (*io) memset(dst, 0x66, *io);
        *io = seen.out_len;
        if (total) *total = 1234u;
    }
    return note(h, 5u);
}
static cart_err_t h_launch(cart_host_t *h, const char *id, const uint8_t *args, size_t n)
{
    seen.p = args; seen.n = n;
    keep_text(id, CART_APP_ID_MAX);
    return note(h, 6u);
}
static void h_log(cart_host_t *h, int level, const char *msg, size_t n)
{
    seen.a = (uint32_t)level; seen.p = msg; seen.n = n;
    (void)note(h, 7u);
}
static const cart_guest_ops_t ops = {h_bind, h_call, h_start, h_drop, h_blob, h_launch, h_log};

static cart_rv32vm_runner_t vm;
static cart_runner_t r;

static void make(const uint32_t *code, uint32_t words)
{
    static uint8_t manifest[64], ro[RO_SIZE];
    const uint32_t m = (uint32_t)cart_tlv_minimal(manifest, "app");
    memset(ro, 'r', sizeof(ro));
    for (uint32_t i = 0u; i < words; ++i) cart_put32(ro + 4u * i, code[i]);
    memset(image, 0, sizeof(image_words));
    const cart_build_section_t s[] = {
        {1u, 0u, manifest, m}, {2u, 0u, ro, sizeof(ro)}, {3u, 0u, initial, sizeof(initial)}
    };
    image_len = cart_build(image, sizeof(image_words), s, 3u);
}

static void load(void)
{
    const cart_sys_hal_t sys = {.alloc_fn = get, .free_fn = put, .now_us = now};
    cart_rv32vm_runner_init(&vm, &sys);
    r = cart_rv32vm_runner_interface(&vm);
    assert(r.load(r.ctx, image, image_len) == CART_OK);
}

static cart_step_status_t step(const cart_event_t *ev, uint32_t budget)
{
    return r.step(r.ctx, HOST, &ops, ev, budget, 0u);
}

static const cart_event_t event = {.type = CART_EV_KEY, .arg0 = 5u, .payload_len = 3u, .payload = "abc"};

static void test_enter_and_resume(void)
{
    static const uint32_t loop[] = {COUNT, BACK_4};
    make(loop, 2u);
    load();
    assert(step(NULL, 10u) == CART_STEP_FAULT); /* nothing to resume */

    /* Even with no budget and no time the event is taken, and only once. */
    clock_us = 100u;
    assert(r.step(r.ctx, HOST, &ops, &event, 0u, 50u) == CART_STEP_BUDGET_HIT);
    assert(vm.vm.pc == RO && vm.vm.x[2] == RW + STACK && vm.vm.x[A0] == RW + STACK);
    for (uint32_t i = 0u; i < 32u; ++i) assert(i == 2u || i == A0 || vm.vm.x[i] == 0u);
    assert(memcmp(vm.vm.rw + STACK, &event, sizeof(event)) == 0);
    assert(memcmp(vm.vm.rw + STACK + 96u, initial, sizeof(initial)) == 0);
    for (uint32_t i = 0u; i < RAM; ++i) { /* everything else is zero */
        assert((i >= STACK && i < STACK + 102u) || vm.vm.rw[i] == 0u);
    }
    assert(r.step(r.ctx, HOST, &ops, NULL, 1000u, 50u) == CART_STEP_BUDGET_HIT && vm.vm.x[5] == 0u);
    assert(r.step(r.ctx, HOST, &ops, NULL, 1000u, 100u) == CART_STEP_BUDGET_HIT && vm.vm.x[5] == 0u);

    uint32_t total = 0u; /* exact to the instruction, whatever the slices */
    const uint32_t budgets[] = {2u, 1022u, 1024u, 1026u, 50000u};
    for (size_t i = 0u; i < 5u; ++i) {
        assert(step(NULL, budgets[i]) == CART_STEP_BUDGET_HIT);
        total += budgets[i];
        assert(vm.vm.x[5] == total / 2u);
    }
    clock_step = 10u; /* looks at the clock every 1,024 instructions */
    assert(r.step(r.ctx, HOST, &ops, NULL, UINT32_MAX, clock_us + 35u) == CART_STEP_BUDGET_HIT);
    assert(vm.vm.x[5] - total / 2u == 3u * 512u);
    clock_step = 0u;
    assert(step(&event, 10u) == CART_STEP_FAULT); /* still busy with the first */
    r.unload(r.ctx);
    r.unload(r.ctx);
    assert(allocs == 0u && step(&event, 10u) == CART_STEP_FAULT);
}

static void test_results(void)
{
    static const uint32_t ret[] = {ECALL, BACK_4};
    make(ret, 2u);
    load();
    static const struct { uint32_t a0; cart_step_status_t st; } end[] = {
        {CART_APP_EXIT, CART_STEP_EXITED}, {CART_APP_FAIL, CART_STEP_FAULT},
        {99u, CART_STEP_FAULT}, {UINT32_MAX, CART_STEP_FAULT}
    };
    for (size_t i = 0u; i < 4u; ++i) {
        /* WAIT, then MORE, then one of the endings; one instruction is enough */
        assert(step(&event, 0u) == CART_STEP_BUDGET_HIT);
        vm.vm.x[A0] = CART_APP_WAIT;
        assert(step(NULL, 1u) == CART_STEP_WAITING);
        assert(step(&event, 0u) == CART_STEP_BUDGET_HIT);
        vm.vm.x[A0] = CART_APP_MORE;
        vm.vm.x[7] = 1u;
        assert(step(NULL, 1u) == CART_STEP_BUDGET_HIT);
        assert(step(NULL, 0u) == CART_STEP_BUDGET_HIT); /* called again, with NULL */
        assert(vm.vm.pc == RO && vm.vm.x[A0] == 0u && vm.vm.x[7] == 0u && vm.vm.x[2] == RW + STACK);
        vm.vm.x[A0] = end[i].a0;
        assert(step(NULL, 1u) == end[i].st);
        assert((vm.fault.what != NULL) == (end[i].st == CART_STEP_FAULT));
        assert(!vm.fault.what || (vm.fault.pc == RO && vm.fault.addr == end[i].a0));
        assert(step(NULL, 1u) == CART_STEP_FAULT && step(&event, 1u) == CART_STEP_FAULT);
        r.unload(r.ctx);
        assert(r.load(r.ctx, image, image_len) == CART_OK && !vm.fault.what);
    }
    /* An event cannot arrive between MORE and the call it asks for. */
    assert(step(&event, 0u) == CART_STEP_BUDGET_HIT);
    vm.vm.x[A0] = CART_APP_MORE;
    assert(step(NULL, 1u) == CART_STEP_BUDGET_HIT && step(&event, 1u) == CART_STEP_FAULT);
    r.unload(r.ctx);
}

static void test_load(void)
{
    static const uint32_t ret[] = {ECALL, BACK_4};
    make(ret, 2u);
    load();
    assert(r.load(r.ctx, image, image_len) == CART_ERR_BUSY);
    memset(vm.vm.rw, 0xEE, RAM); /* a relaunch starts from scratch */
    r.unload(r.ctx);
    assert(r.load(r.ctx, image, image_len) == CART_OK);
    assert(vm.vm.rw[0] == 0u && vm.vm.rw[RAM - 1u] == 0u && vm.vm.rw[STACK + 96u] == initial[0]);
    r.unload(r.ctx);

    assert(r.load(r.ctx, NULL, image_len) == CART_ERR_INVALID);
    assert(r.load(r.ctx, image + 1, image_len) == CART_ERR_INVALID);
    for (uint32_t n = 0u; n < image_len; ++n) { /* cut short anywhere */
        assert(r.load(r.ctx, image, n) == CART_ERR_INVALID);
    }
    cart_put32(image + 20, 1024u + 96u); /* the loader let a bad header through */
    cart_seal(image, image_len, false);
    assert(r.load(r.ctx, image, image_len) == CART_ERR_INVALID);
    make(ret, 2u);
    cart_put32(image + 8, 2u);
    cart_seal(image, image_len, false);
    assert(r.load(r.ctx, image, image_len) == CART_ERR_VERSION);
    make(ret, 2u);
    fail_alloc = true;
    assert(r.load(r.ctx, image, image_len) == CART_ERR_NOMEM);
    fail_alloc = false;
    assert(allocs == 0u && r.load(r.ctx, image, image_len) == CART_OK);
    r.unload(r.ctx);
}

static void test_faults(void)
{
    static const struct { uint32_t code; const char *what; uint32_t addr; } t[] = {
        {0x00000000u, "illegal instruction", RO}, {0x00100073u, "breakpoint", RO},
        {0x00002003u, "load from a bad address", 0u},  /* lw zero, 0(zero) */
        {0x0000A023u, "store to a bad address", 0u},   /* sw zero, 0(ra) */
        {0x00008067u, "jump to a bad address", 0u},    /* ret with ra = 0 */
    };
    for (size_t i = 0u; i < sizeof(t) / sizeof(t[0]); ++i) {
        make(&t[i].code, 1u);
        load();
        assert(step(&event, 10u) == CART_STEP_FAULT);
        assert(strcmp(vm.fault.what, t[i].what) == 0 && vm.fault.addr == t[i].addr);
        assert(vm.fault.pc == (i == 4u ? 0u : RO));
        r.unload(r.ctx);
        assert(vm.fault.what != NULL); /* still there for the log */
    }
}

/* ---- Calls. Registers are set by hand, then one instruction runs. ---- */
static bool call(uint32_t number, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4,
                 uint32_t a5)
{
    const uint32_t args[6] = {a0, a1, a2, a3, a4, a5};
    static const uint32_t code[] = {ECALL, BACK_4, ECALL, BACK_8};
    if (!image_words[0]) make(code, 4u);
    if (vm.vm.rw) r.unload(r.ctx);
    load();
    assert(step(&event, 0u) == CART_STEP_BUDGET_HIT);
    memset(vm.vm.rw, 'w', RAM);
    memcpy(vm.vm.rw + RAM - 3u, "ab", 3u); /* text that ends with the segment */
    cart_put32(vm.vm.rw + 101, 8u);        /* an unaligned size */
    cart_put32(vm.vm.rw + 200, 0u);
    memset(vm.vm.rw + 300, 0, 4u);
    for (uint32_t i = 0u; i < 6u; ++i) vm.vm.x[A0 + i] = args[i];
    vm.vm.x[A7] = number;
    const uint32_t before = seen.calls;
    const cart_step_status_t st = step(NULL, 1u);
    assert(seen.calls == before + (st == CART_STEP_BUDGET_HIT ? 1u : 0u));
    if (st == CART_STEP_BUDGET_HIT) {
        assert(vm.vm.pc == RO + 4u && seen.call == number);
        assert(vm.vm.x[A0] == (number == 7u ? args[0] : (uint32_t)seen.ret));
        for (uint32_t i = 1u; i < 6u; ++i) assert(vm.vm.x[A0 + i] == args[i]);
        return true;
    }
    assert(st == CART_STEP_FAULT && vm.fault.what && vm.fault.pc == RO);
    return false;
}
#define CALL(...) FILL(__VA_ARGS__, 0u, 0u, 0u, 0u, 0u, 0u)
#define FILL(n, a, b, c, d, e, f, ...) call(n, a, b, c, d, e, f)
#define HOSTP(addr) ((const void *)(vm.vm.rw + ((addr) - RW)))

static void test_calls(void)
{
    const uint32_t END = RW + RAM, RO_END = RO + RO_SIZE;
    memset(image_words, 0, sizeof(image_words));
    seen.ret = CART_ERR_BUSY;
    seen.write = false;

    /* bind(name, version, out) */
    assert(CALL(1u, END - 3u, 7u, RW + 51u) && strcmp(seen.text, "ab") == 0 && seen.a == 7u);
    assert(memcmp(HOSTP(RW + 51u), "ww", 2u) == 0); /* failed calls write nothing */
    seen.write = true;
    assert(CALL(1u, END - 3u, 7u, RW + 51u) && memcmp(HOSTP(RW + 50u), "w\xEF\xBEw", 4u) == 0);
    assert(CALL(1u, END - 1u, 7u, END - 2u));
    assert(CALL(1u, RW, 7u, RW + 60u) && seen.p == HOSTP(RW)); /* 24 bytes, no NUL: Core's business */
    assert(!CALL(1u, RO_END - 23u, 7u, RW + 60u) && vm.fault.addr == RO_END); /* segment ends first */
    assert(CALL(1u, RO_END - 24u, 7u, RW + 60u));
    assert(!CALL(1u, 0u, 7u, RW + 60u) && vm.fault.addr == 0u);
    assert(!CALL(1u, UINT32_MAX, 7u, RW + 60u) && !CALL(1u, END, 7u, RW + 60u));
    assert(!CALL(1u, END - 1u, 7u, 0u) && !CALL(1u, END - 1u, 7u, RO + 32u));
    assert(!CALL(1u, END - 1u, 7u, END - 1u) && vm.fault.addr == END - 1u);

    /* call(svc, op, req, req_len, resp, resp_io_len) */
    seen.write = false;
    assert(CALL(2u, 0x10003u, 0x20004u, RO, RO_SIZE, RW + 8u, RW + 101u)); /* size is 8 */
    assert(seen.a == 3u && seen.b == 4u && seen.n == RO_SIZE && seen.room == 8u && seen.q == HOSTP(RW + 8u));
    assert(cart_get32((const uint8_t *)HOSTP(RW + 101u)) == 8u);
    seen.write = true;
    seen.out_len = 6u;
    assert(CALL(2u, 3u, 4u, END - 5u, 5u, END - 8u, RW + 101u));
    assert(((const uint8_t *)HOSTP(END - 8u))[7] == 0x77u && cart_get32((const uint8_t *)HOSTP(RW + 101u)) == 6u);
    seen.out_len = 0u;
    assert(CALL(2u, 3u, 4u, 0xFFFFFFF0u, 0u, 0x1234u, RW + 200u)); /* empty: address ignored */
    assert(seen.p == NULL && seen.q == NULL && seen.room == 0u);
    assert(CALL(2u, 3u, 4u, END, 0u, END, 0u) && seen.room == SIZE_MAX && seen.q == NULL);
    assert(!CALL(2u, 3u, 4u, 0u, 1u, 0u, 0u) && !CALL(2u, 3u, 4u, RO_END - 1u, 2u, 0u, 0u));
    assert(!CALL(2u, 3u, 4u, RW + 4u, UINT32_MAX, 0u, 0u) && !CALL(2u, 3u, 4u, RW - 4u, 8u, 0u, 0u));
    assert(!CALL(2u, 3u, 4u, 0u, 0u, 0u, RW + 101u) && !CALL(2u, 3u, 4u, 0u, 0u, RO, RW + 101u));
    assert(!CALL(2u, 3u, 4u, 0u, 0u, END - 7u, RW + 101u) && !CALL(2u, 3u, 4u, 0u, 0u, RW, RO));
    assert(!CALL(2u, 3u, 4u, 0u, 0u, RW, END - 3u) && !CALL(2u, 3u, 4u, 0u, 0u, RW, RW + 400u));

    /* start(svc, op, req, req_len, out) */
    assert(CALL(3u, 3u, 4u, RW, 9u, RW + 77u) && seen.n == 9u && seen.p == HOSTP(RW));
    assert(cart_get32((const uint8_t *)HOSTP(RW + 77u)) == 0xCAFEF00Du);
    assert(CALL(3u, 3u, 4u, 0u, 0u, END - 4u) && seen.p == NULL);
    seen.write = false;
    assert(CALL(3u, 3u, 4u, RW, 9u, RW + 77u) && memcmp(HOSTP(RW + 77u), "wwww", 4u) == 0);
    assert(CALL(5u, 11u, 12u, RW, RW + 101u, RW + 105u) && memcmp(HOSTP(RW + 105u), "wwww", 4u) == 0);
    seen.write = true;
    assert(!CALL(3u, 3u, 4u, 0u, 9u, RW) && !CALL(3u, 3u, 4u, 0u, 0u, 0u));
    assert(!CALL(3u, 3u, 4u, 0u, 0u, END - 3u) && !CALL(3u, 3u, 4u, 0u, 0u, RO));

    assert(CALL(4u, 0xABCD0001u) && seen.a == 0xABCD0001u);

    /* blob_read(blob, offset, dst, io_len, out_total) */
    seen.out_len = 3u;
    assert(CALL(5u, 11u, 12u, RW, RW + 101u, RW + 105u) && seen.a == 11u && seen.b == 12u);
    assert(seen.room == 8u && memcmp(HOSTP(RW), "ffffffffw", 9u) == 0);
    assert(cart_get32((const uint8_t *)HOSTP(RW + 101u)) == 3u);
    assert(cart_get32((const uint8_t *)HOSTP(RW + 105u)) == 1234u);
    assert(CALL(5u, 11u, 12u, 0u, RW + 200u, 0u) && seen.q == NULL && seen.p == NULL);
    assert(!CALL(5u, 11u, 12u, RW, 0u, 0u) && !CALL(5u, 11u, 12u, 0u, RW + 101u, 0u));
    assert(!CALL(5u, 11u, 12u, RO, RW + 101u, 0u) && !CALL(5u, 11u, 12u, RW, RW + 101u, RO));
    assert(!CALL(5u, 11u, 12u, RW, RW + 101u, END - 3u) && !CALL(5u, 11u, 12u, RW, RO, 0u));
    assert(!CALL(5u, 11u, 12u, RW, END - 3u, 0u) && vm.fault.addr == END - 3u);

    /* launch(app_id, args, args_len) */
    assert(CALL(6u, END - 3u, RO, 64u) && strcmp(seen.text, "ab") == 0 && seen.n == 64u);
    assert(CALL(6u, RW, 0u, 0u) && seen.p == NULL); /* 32 bytes, no NUL */
    assert(CALL(6u, END - 3u, RW, 65u)); /* too long is for Core to refuse */
    assert(!CALL(6u, RO_END - 31u, 0u, 0u) && !CALL(6u, 0u, 0u, 0u) && !CALL(6u, END - 3u, 0u, 1u));
    assert(!CALL(6u, END - 3u, RO, RO_SIZE + 1u));

    /* log(level, msg, len), which returns nothing */
    assert(CALL(7u, (uint32_t)-2, RO, 5u) && (int32_t)seen.a == -2 && seen.n == 5u);
    assert(CALL(7u, 1u, 0u, 0u) && seen.p == NULL);
    assert(!CALL(7u, 1u, 0u, 5u) && !CALL(7u, 1u, END - 1u, 2u));

    assert(!CALL(8u, 0u) && strcmp(vm.fault.what, "unknown call") == 0 && vm.fault.addr == 8u);
    assert(!CALL(UINT32_MAX, 0u));
    r.unload(r.ctx);
    assert(allocs == 0u);
}

int main(void)
{
    test_enter_and_resume();
    test_results();
    test_load();
    test_faults();
    test_calls();
    return 0;
}
