#include "rv32vm_runner.h"

#include "cart_guest.h"
#include "cart_image.h"

#include <string.h>

/* Instructions between two looks at the clock. */
#define SLICE_INSNS 1024u

_Static_assert(sizeof(cart_event_t) <= CART_GUEST_EVENT_BYTES, "event copy fits its area");

enum {
    PHASE_EMPTY = 0,
    PHASE_IDLE,       /* waiting for an event */
    PHASE_IN_CALL,    /* on_event has not returned */
    PHASE_AWAIT_MORE, /* on_event asked to be called again with NULL */
    PHASE_DEAD        /* exited or faulted; only unload is left */
};

enum { SP = 2, A0 = 10, A1, A2, A3, A4, A5, A7 = 17 }; /* registers */

/* Call numbers, in step with sdk/cart/calls.S. */
enum {
    CALL_RETURN = 0, CALL_SVC_BIND, CALL_SVC_CALL, CALL_SVC_START, CALL_HANDLE_DROP,
    CALL_BLOB_READ, CALL_LAUNCH_APP, CALL_LOG_MSG
};

uint32_t cart_rv32vm_isa_flags(void) { return CVM_ENABLE_RVC ? CART_IMAGE_ISA_RVC : 0u; }

static cart_err_t vm_load(void *ctx, const uint8_t *image, size_t image_len)
{
    cart_rv32vm_runner_t *r = (cart_rv32vm_runner_t *)ctx;
    if (r->phase != PHASE_EMPTY) return CART_ERR_BUSY;
    if (!image || (uintptr_t)image % 4u != 0u) return CART_ERR_INVALID;

    /* Memory safety must not depend on which loader the product chose. */
    cart_image_info_t info;
    const cart_err_t err = cart_image_parse(image, image_len, cart_rv32vm_isa_flags(), &info);
    if (err != CART_OK) return err;
    if (info.load_bytes > image_len) return CART_ERR_INVALID;

    uint8_t *rw = (uint8_t *)r->sys.alloc_fn(r->sys.ctx, info.ram_bytes);
    if (!rw) return CART_ERR_NOMEM;
    memset(rw, 0, info.ram_bytes);
    if (info.data.length != 0u) {
        memcpy(rw + info.stack_bytes + CART_GUEST_EVENT_BYTES, image + info.data.offset,
               info.data.length);
    }
    r->vm = (cvm_t){
        .ro = image + info.ro.offset, .ro_base = CART_GUEST_RO_BASE, .ro_size = info.ro.length,
        .rw = rw, .rw_base = CART_GUEST_RW_BASE, .rw_size = info.ram_bytes
    };
    r->entry = info.entry;
    r->stack_bytes = info.stack_bytes;
    r->fault = (cart_rv32vm_fault_t){0};
    r->phase = PHASE_IDLE;
    return CART_OK;
}

static void vm_unload(void *ctx)
{
    cart_rv32vm_runner_t *r = (cart_rv32vm_runner_t *)ctx;
    if (r->vm.rw) r->sys.free_fn(r->sys.ctx, r->vm.rw);
    r->vm = (cvm_t){0};
    r->phase = PHASE_EMPTY;
}

/* Sets up one call of on_event. The event is copied, so the caller's may go. */
static void enter(cart_rv32vm_runner_t *r, const cart_event_t *ev)
{
    memset(r->vm.x, 0, sizeof(r->vm.x));
    r->vm.x[SP] = CART_GUEST_RW_BASE + r->stack_bytes;
    if (ev) {
        memcpy(r->vm.rw + r->stack_bytes, ev, sizeof(*ev));
        r->vm.x[A0] = CART_GUEST_RW_BASE + r->stack_bytes;
    }
    r->vm.pc = r->entry;
    r->phase = PHASE_IN_CALL;
}

/* ---- Arguments. Each helper returns false after recording a fault. ---- */

static bool bad_pointer(cart_rv32vm_runner_t *r, uint32_t addr)
{
    r->fault = (cart_rv32vm_fault_t){"bad pointer in a call", r->vm.pc - 4u, addr};
    return false;
}

/* An empty buffer becomes NULL whatever its address, which in C may be one past
 * the end of a segment. Anything else has to be valid in full. */
static bool in_bytes(cart_rv32vm_runner_t *r, uint32_t addr, uint32_t len, const uint8_t **out)
{
    *out = (const uint8_t *)cvm_read_ptr(&r->vm, addr, len);
    return *out || len == 0u || bad_pointer(r, addr);
}

static bool out_bytes(cart_rv32vm_runner_t *r, uint32_t addr, uint32_t len, uint8_t **out)
{
    *out = (uint8_t *)cvm_write_ptr(&r->vm, addr, len);
    return *out || len == 0u || bad_pointer(r, addr);
}

/* Text of up to max bytes with its NUL. Looks no further than that NUL, so text
 * at the very end of a segment is fine. Without one in max bytes the text goes
 * on as it is and Core answers, as it does for a native application. */
static bool in_text(cart_rv32vm_runner_t *r, uint32_t addr, uint32_t max, const char **out)
{
    for (uint32_t i = 0u; i < max; ++i) {
        const char *s = (const char *)cvm_read_ptr(&r->vm, addr, i + 1u); /* in one segment */
        if (!s) return bad_pointer(r, addr + i);
        *out = s;
        if (s[i] == '\0') break;
    }
    return true;
}

/* Guest sizes are 32 bits wide and may sit at any address. */
static size_t get_size(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static void put_size(uint8_t *p, size_t size)
{
    const uint32_t v = (uint32_t)size;
    memcpy(p, &v, sizeof(v));
}

/* ---- The seven calls. Scalars narrower than a register were widened by the
 * guest's compiler, so the casts only drop what an honest caller never sets.
 * Output goes through locals that start with the old value: a call that fails
 * without writing leaves guest memory as it was. ---- */

static bool call_bind(cart_rv32vm_runner_t *r, cart_host_t *host, const cart_guest_ops_t *ops)
{
    uint32_t *x = r->vm.x;
    const char *name;
    uint8_t *out;
    uint16_t id;
    if (!in_text(r, x[A0], CART_SVC_NAME_MAX, &name) || !out_bytes(r, x[A2], sizeof(id), &out)) {
        return false;
    }
    memcpy(&id, out, sizeof(id));
    x[A0] = (uint32_t)ops->svc_bind(host, name, (uint16_t)x[A1], &id);
    memcpy(out, &id, sizeof(id));
    return true;
}

static bool call_call(cart_rv32vm_runner_t *r, cart_host_t *host, const cart_guest_ops_t *ops)
{
    uint32_t *x = r->vm.x;
    const uint8_t *req;
    uint8_t *resp = NULL, *io = NULL;
    size_t len = 0u;
    if (!in_bytes(r, x[A2], x[A3], &req)) return false;
    if (x[A5] != 0u) { /* optional */
        if (!out_bytes(r, x[A5], 4u, &io)) return false;
        len = get_size(io);
        if (!out_bytes(r, x[A4], (uint32_t)len, &resp)) return false;
    }
    x[A0] = (uint32_t)ops->svc_call(host, (uint16_t)x[A0], (uint16_t)x[A1], req, x[A3], resp,
                                    io ? &len : NULL);
    if (io) put_size(io, len);
    return true;
}

static bool call_start(cart_rv32vm_runner_t *r, cart_host_t *host, const cart_guest_ops_t *ops)
{
    uint32_t *x = r->vm.x;
    const uint8_t *req;
    uint8_t *out;
    uint32_t id;
    if (!in_bytes(r, x[A2], x[A3], &req) || !out_bytes(r, x[A4], sizeof(id), &out)) return false;
    memcpy(&id, out, sizeof(id));
    x[A0] = (uint32_t)ops->svc_start(host, (uint16_t)x[A0], (uint16_t)x[A1], req, x[A3], &id);
    memcpy(out, &id, sizeof(id));
    return true;
}

static bool call_blob_read(cart_rv32vm_runner_t *r, cart_host_t *host, const cart_guest_ops_t *ops)
{
    uint32_t *x = r->vm.x;
    uint8_t *dst, *io, *out_total = NULL;
    uint32_t total = 0u;
    if (!out_bytes(r, x[A3], 4u, &io)) return false;
    size_t len = get_size(io);
    if (!out_bytes(r, x[A2], (uint32_t)len, &dst)) return false;
    if (x[A4] != 0u) { /* optional */
        if (!out_bytes(r, x[A4], sizeof(total), &out_total)) return false;
        memcpy(&total, out_total, sizeof(total));
    }
    x[A0] = (uint32_t)ops->blob_read(host, x[A0], x[A1], dst, &len, out_total ? &total : NULL);
    put_size(io, len);
    if (out_total) memcpy(out_total, &total, sizeof(total));
    return true;
}

static bool call_launch(cart_rv32vm_runner_t *r, cart_host_t *host, const cart_guest_ops_t *ops)
{
    uint32_t *x = r->vm.x;
    const char *app_id;
    const uint8_t *args;
    if (!in_text(r, x[A0], CART_APP_ID_MAX, &app_id) || !in_bytes(r, x[A1], x[A2], &args)) {
        return false;
    }
    x[A0] = (uint32_t)ops->launch_app(host, app_id, args, x[A2]);
    return true;
}

static bool call_log(cart_rv32vm_runner_t *r, cart_host_t *host, const cart_guest_ops_t *ops)
{
    const uint32_t *x = r->vm.x;
    const uint8_t *msg;
    if (!in_bytes(r, x[A1], x[A2], &msg)) return false;
    ops->log_msg(host, (int)(int32_t)x[A0], (const char *)msg, x[A2]);
    return true;
}

static bool host_call(cart_rv32vm_runner_t *r, cart_host_t *host, const cart_guest_ops_t *ops)
{
    switch (r->vm.x[A7]) {
    case CALL_SVC_BIND:   return call_bind(r, host, ops);
    case CALL_SVC_CALL:   return call_call(r, host, ops);
    case CALL_SVC_START:  return call_start(r, host, ops);
    case CALL_HANDLE_DROP:
        r->vm.x[A0] = (uint32_t)ops->handle_drop(host, r->vm.x[A0]);
        return true;
    case CALL_BLOB_READ:  return call_blob_read(r, host, ops);
    case CALL_LAUNCH_APP: return call_launch(r, host, ops);
    case CALL_LOG_MSG:    return call_log(r, host, ops);
    default:
        r->fault = (cart_rv32vm_fault_t){"unknown call", r->vm.pc - 4u, r->vm.x[A7]};
        return false;
    }
}

static cart_step_status_t die(cart_rv32vm_runner_t *r, cart_step_status_t status)
{
    r->phase = PHASE_DEAD;
    return status;
}

static cart_step_status_t returned(cart_rv32vm_runner_t *r)
{
    switch (r->vm.x[A0]) {
    case CART_APP_WAIT:
        r->phase = PHASE_IDLE;
        return CART_STEP_WAITING;
    case CART_APP_MORE:
        r->phase = PHASE_AWAIT_MORE;
        return CART_STEP_BUDGET_HIT;
    case CART_APP_EXIT:
        return die(r, CART_STEP_EXITED);
    default:
        r->fault = (cart_rv32vm_fault_t){"application failed", r->vm.pc - 4u, r->vm.x[A0]};
        return die(r, CART_STEP_FAULT);
    }
}

static const char *fault_text(cvm_fault_t fault)
{
    switch (fault) {
    case CVM_FAULT_FETCH: return "jump to a bad address";
    case CVM_FAULT_LOAD:  return "load from a bad address";
    case CVM_FAULT_STORE: return "store to a bad address";
    case CVM_FAULT_BREAK: return "breakpoint";
    default:              return "illegal instruction";
    }
}

static cart_step_status_t vm_step(void *ctx, cart_host_t *host, const cart_guest_ops_t *ops,
                                  const cart_event_t *ev_or_null, uint32_t insn_budget,
                                  uint64_t deadline_us)
{
    cart_rv32vm_runner_t *r = (cart_rv32vm_runner_t *)ctx;
    /* Core has already dequeued the event and will not offer it twice: take it
     * before looking at the budget. A step that fits no phase is a host bug. */
    if (ev_or_null ? r->phase != PHASE_IDLE
                   : r->phase != PHASE_IN_CALL && r->phase != PHASE_AWAIT_MORE) {
        return CART_STEP_FAULT;
    }
    if (r->phase != PHASE_IN_CALL) enter(r, ev_or_null);

    while (insn_budget > 0u && (deadline_us == 0u || r->sys.now_us(r->sys.ctx) < deadline_us)) {
        uint32_t used = 0u;
        const cvm_stop_t stop =
            cvm_run(&r->vm, insn_budget < SLICE_INSNS ? insn_budget : SLICE_INSNS, &used);
        insn_budget -= used;
        if (stop == CVM_FAULT) {
            r->fault = (cart_rv32vm_fault_t){fault_text(r->vm.fault), r->vm.pc, r->vm.fault_addr};
            return die(r, CART_STEP_FAULT);
        }
        if (stop == CVM_ECALL) { /* pc is past it, so finish it in this step */
            if (r->vm.x[A7] == CALL_RETURN) return returned(r);
            if (!host_call(r, host, ops)) return die(r, CART_STEP_FAULT);
        }
    }
    return CART_STEP_BUDGET_HIT;
}

void cart_rv32vm_runner_init(cart_rv32vm_runner_t *r, const cart_sys_hal_t *sys)
{
    *r = (cart_rv32vm_runner_t){.sys = *sys};
}

cart_runner_t cart_rv32vm_runner_interface(cart_rv32vm_runner_t *r)
{
    return (cart_runner_t){.ctx = r, .load = vm_load, .step = vm_step, .unload = vm_unload};
}
