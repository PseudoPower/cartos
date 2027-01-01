#include "app_launcher.h"
#include "cart_catalog.h"

#define MAX_ITEMS 8u

typedef struct {
    uint16_t            probe;
    uint16_t            catalog;
    uint8_t             count;
    char                ids[MAX_ITEMS][CART_APP_ID_MAX];
    uint8_t             buf[CART_CATALOG_BUF(2u)];
    cart_catalog_item_t item;
    cart_catalog_page_t page;
    uint8_t             out[CART_CATALOG_ITEM_SIZE];
} state_t;

static bool report(const state_t *s, uint16_t op, const uint8_t *data, size_t len)
{
    return cart_svc_call(s->probe, op, data, len, NULL, NULL) == CART_OK;
}

static bool refresh(state_t *s)
{
    uint32_t at = 0u;
    s->count = 0u;
    do {
        if (cart_catalog_fetch(s->catalog, at, 2u, s->buf, sizeof(s->buf), &s->page) != CART_OK) {
            return false;
        }
        while (cart_catalog_next(&s->page, &s->item)) {
            if (s->count == MAX_ITEMS) return false;
            memcpy(s->ids[s->count++], s->item.id, CART_APP_ID_MAX);
            cart_wr_t w = cart_wr_init(s->out, sizeof(s->out));
            cart_catalog_item_encode(&w, &s->item);
            if (w.bad || !report(s, LAUNCHER_ITEM, s->out, w.len)) return false;
        }
        at = s->page.head.next_offset;
    } while (!cart_catalog_last(&s->page));
    return report(s, LAUNCHER_LISTED, &s->count, 1u);
}

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev) return CART_APP_WAIT;
    switch (ev->type) {
    case CART_EV_APP_START:
        if (cart_svc_bind("probe", 1u, &s->probe) != CART_OK ||
            cart_svc_bind(CART_CATALOG_SERVICE, CART_CATALOG_VERSION, &s->catalog) != CART_OK) {
            return CART_APP_FAIL;
        }
        return refresh(s) ? CART_APP_WAIT : CART_APP_FAIL;
    case CART_EV_KEY: {
        uint8_t args[CART_LAUNCH_ARGS_MAX];
        for (size_t i = 0u; i < sizeof(args); ++i) args[i] = (uint8_t)i;
        if (ev->arg0 >= s->count) return CART_APP_FAIL;
        return cart_launch_app(s->ids[ev->arg0], args, sizeof(args)) == CART_OK ? CART_APP_WAIT
                                                                                : CART_APP_FAIL;
    }
    case CART_EV_LAUNCH_FAILED:
        return report(s, LAUNCHER_FAILED, ev->payload, ev->payload_len) ? CART_APP_WAIT : CART_APP_FAIL;
    case CART_EV_APP_PAUSE:
        (void)report(s, LAUNCHER_PAUSED, NULL, 0u);
        return CART_APP_WAIT;
    default:
        return CART_APP_WAIT;
    }
}

const cart_native_app_entry_t app_launcher = {sizeof(state_t), on_event};
