/* Executable contract tests. Pump/worker/display integration belongs to T01–T17. */
#include "cart_rules.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

typedef struct {
    unsigned calls;
    uint32_t id;
    const uint8_t *buf;
} releases_t;

static void record_release(void *ctx, uint32_t id, const uint8_t *buf)
{
    releases_t *r = ctx;
    ++r->calls;
    r->id = id;
    r->buf = buf;
}

static void test_load_ownership(void)
{
    releases_t r = {0};
    const cart_app_loader_t loader = {.ctx = &r, .release_load = record_release};
    const uint8_t a[] = {1}, b[] = {2};
    cart_load_ref_t active = {1, a}, candidate = {2, NULL}, pending = {0}, loading = {0};

    /* T09/T11: abort after successful inspect but before PAUSE. */
    assert(cart_move_load(&pending, &candidate));
    assert(!cart_move_load(&active, &pending));
    cart_drop_load(&loader, &candidate);
    assert(r.calls == 0);
    cart_drop_load(&loader, &pending);
    cart_drop_load(&loader, &pending);
    assert(r.calls == 1 && r.id == 2 && r.buf == NULL);
    cart_drop_load(&loader, &active);
    assert(r.calls == 2 && r.id == 1 && r.buf == a);

    /* A failed runner.load and an eventual unload both return the exact buffer. */
    for (uint32_t id = 3; id <= 4; ++id) {
        candidate.id = id;
        assert(cart_move_load(&pending, &candidate));
        assert(cart_move_load(&loading, &pending));
        loading.buf = b;
        if (id == 4) assert(cart_move_load(&active, &loading));
        cart_drop_load(&loader, &loading);
        cart_drop_load(&loader, &active);
        assert(r.calls == id && r.id == id && r.buf == b);
    }
}

static void test_event_clock(void)
{
    /* T04: pre-step at 299 ms, final return at 301 ms, and late reschedule. */
    cart_event_clock_t event = {.wall_deadline_us = 300000};
    assert(!cart_event_expired(&event, 299000));
    assert(cart_step_deadline(&event, 299000, 303000) == 300000);
    assert(cart_event_expired(&event, 300000));
    assert(cart_event_expired(&event, 301000));
    assert(cart_step_deadline(&event, 288000, 292000) == 292000);
    assert(cart_event_expired(&event, 304000));

    event.exec_limit_us = 100000;
    event.exec_used_us = 99000;
    assert(cart_step_deadline(&event, 150000, 154000) == 151000);
    event.exec_used_us = cart_add_us(event.exec_used_us, 1000);
    assert(cart_event_expired(&event, 151000));

    /* T13: max_time_us == 0 leaves PAUSE enabled. */
    const cart_event_clock_t pause = {.wall_deadline_us = cart_deadline_us(4000, 30000)};
    assert(cart_step_deadline(&pause, 4000, cart_deadline_us(4000, 0)) == 34000);
    assert(cart_event_expired(&pause, 34000));
    assert(cart_earlier_deadline(0, 0) == 0);
    assert(cart_earlier_deadline(4000, 0) == 4000);
    assert(cart_deadline_us(UINT64_MAX - 1, 4000) == UINT64_MAX);
}

static void count_issue(void *ctx, const cart_preflight_diag_t *diag, bool optional)
{
    unsigned *counts = ctx;
    assert(diag->reason == CART_PF_SVC_MISSING);
    ++counts[optional ? 1 : 0];
}

static void test_failure_slot(void)
{
    /* T08/T10: diagnostics from later issues or launches cannot overwrite B. */
    unsigned counts[2] = {0};
    cart_preflight_diag_t first = {0};
    cart_preflight_diag_t issue = {
        .app_id = "B", .reason = CART_PF_SVC_MISSING, .detail_name = "reader", .expected = 1
    };
    cart_report_issue(&first, count_issue, counts, &issue, false);
    strcpy(issue.detail_name, "archive");
    cart_report_issue(&first, count_issue, counts, &issue, false);
    strcpy(issue.detail_name, "crypto");
    cart_report_issue(&first, count_issue, counts, &issue, false);
    strcpy(issue.detail_name, "frontlight");
    cart_report_issue(&first, count_issue, counts, &issue, true);
    assert(counts[0] == 3 && counts[1] == 1);

    cart_event_t slot = {0}, ev = {0};
    assert(cart_save_launch_failure(&slot, 7, &first) == CART_OK);
    first = (cart_preflight_diag_t){.app_id = "C", .reason = CART_PF_MANIFEST_INVALID};
    assert(cart_save_launch_failure(&slot, 7, &first) == CART_ERR_BUSY);
    assert(cart_take_launch_failure(&slot, 7, &ev));
    assert(ev.type == CART_EV_LAUNCH_FAILED && ev.target_app_gen == 7);
    assert(ev.arg0 == CART_PF_SVC_MISSING && ev.payload_len == 64);
    cart_launch_fail_payload_t payload;
    memcpy(&payload, ev.payload, sizeof(payload));
    assert(!strcmp(payload.app_id, "B") && !strcmp(payload.detail_name, "reader"));
    assert(payload.expected == 1 && payload.actual == 0);
    assert(!cart_take_launch_failure(&slot, 7, &ev));
    assert(cart_save_launch_failure(&slot, 7, &first) == CART_OK);
    assert(!cart_take_launch_failure(&slot, 8, &ev));
    assert(slot.target_app_gen == 0);
    first = (cart_preflight_diag_t){0};
    cart_report_issue(&first, NULL, NULL, &issue, true);
    assert(first.reason == CART_PF_OK);
}

static void test_dispatch(void)
{
    /* T06: both queues stay backlogged, then only one side is ready. */
    cart_pick_t last = CART_PICK_NONE;
    for (unsigned i = 0; i < 128; ++i) {
        last = cart_pick_regular(last, true, true);
        assert(last == (i % 2 ? CART_PICK_READY : CART_PICK_FIFO));
    }
    assert(cart_pick_regular(last, false, true) == CART_PICK_READY);
    assert(cart_pick_regular(CART_PICK_FIFO, true, false) == CART_PICK_FIFO);
    assert(cart_pick_regular(last, false, false) == CART_PICK_NONE);
}

static void pin(const cart_surface_desc_t *s) { (void)s; }

static void test_surface_bounds(void)
{
    /* T16: odd widths, one padding byte per row, no palette prefix. */
    static const uint8_t pixels[] = {0x0f, 0xa5, 0xcc, 0xf0, 0x5a, 0xdd};
    cart_surface_desc_t s = {
        .width = 9, .height = 2, .stride = 3, .fmt = CART_PIX_I1,
        .pixels = pixels, .pixel_bytes = sizeof(pixels)
    };
    assert(cart_surface_valid(&s));
    s.stride = 1;
    assert(!cart_surface_valid(&s));
    s.fmt = CART_PIX_I4;
    s.width = 3;
    assert(!cart_surface_valid(&s));
    s.stride = 3;
    assert(cart_surface_valid(&s));
    --s.pixel_bytes;
    assert(!cart_surface_valid(&s));
    ++s.pixel_bytes;
    s.retain = pin;
    assert(!cart_surface_valid(&s));
    s.release = pin;
    assert(cart_surface_valid(&s));
    s.pixels = NULL;
    assert(!cart_surface_valid(&s));
    s.pixels = pixels;
    s.fmt = CART_PIX_RGBA8888;
    s.stride = UINT16_MAX;
    s.width = UINT16_MAX;
    s.pixel_bytes = SIZE_MAX;
    assert(!cart_surface_valid(&s));
}

int main(void)
{
    test_load_ownership();
    test_event_clock();
    test_failure_slot();
    test_dispatch();
    test_surface_bounds();
    return 0;
}
