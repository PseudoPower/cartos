#ifndef CARTOS_UI_V1_H
#define CARTOS_UI_V1_H

/* ui.tree v1: a retained widget tree changed by batches of records.
 *
 * APPLY_BATCH request: records, each 4-byte aligned, at most 4 KiB in all.
 *   op:u8 reserved:u8 size:u16 node_id:u32, then by op
 *     CREATE    kind:u16 reserved:u16 parent_id:u32   appended as last child
 *     SET_PROP  prop:u16 len:u16 value, zero padded to 4 bytes
 *     REMOVE    (nothing)                             the whole subtree
 *     MOVE      parent_id:u32 index:u32               CART_UI_INDEX_END appends
 *     COMMIT    hint:u16 reserved:u16                 node_id 0, once, last
 *   size counts the whole record. Node IDs are chosen by the app, never 0.
 *   A batch applies completely or not at all; the first error is returned.
 *   No response.
 *
 * GET_METRICS: empty request, response
 *   width:u16 height:u16 dpi:u16 reserved:u16 caps:u32                   12 B
 *
 * GET_SIZE: request node_id:u32 (non-zero, 4 B), response
 *   width:u16 height:u16 (both non-zero)                                  4 B
 *   Laid-out logical pixel size of a committed node.
 *
 * FULL_SCREEN: request empty to ask, or on:u32 for what the person chose, response
 *   on:u32, whether the screen is full now                                4 B
 *
 * GET_TEXT: request node_id:u32, response the UTF-8 in a TextInput as it is now,
 *   at most CART_UI_TEXT_MAX bytes, not terminated. CART_ERR_OVERFLOW if the
 *   room given is less than that text.
 *
 * Exactly one Screen may exist. It is the only node with parent 0. To replace
 * it, REMOVE the old one and CREATE the new one in a single batch.
 *
 * Handles in SURFACE / BLOB stay owned by the app. The backend takes its own
 * reference to a surface before the call returns, and copies or decodes a blob,
 * so the app may drop either one right after a successful batch. On Image,
 * setting a non-zero SURFACE clears BLOB, and setting a non-zero BLOB clears
 * SURFACE (releasing any bound surface on commit). A backend that cannot decode
 * images answers a non-zero BLOB with CART_ERR_VERSION.
 *
 * Canvas: a horizontal swipe, a tap in the left or right third, and the page
 * keys are all SWIPE_PAGE. A tap in the middle third is CLICK.
 *
 * With TOUCH a Canvas tells where the finger is, in its own pixels, as TOUCH events.
 * 1: a tap anywhere is TAP, in place of CLICK and the thirds; after a long press
 * HOLD, then MOVE and UP. A swipe stays SWIPE_PAGE. 2: DOWN, MOVE and UP from the
 * first moment, and no swipes; a tap is DOWN and UP alone. A change of TOUCH does
 * not affect a finger that is down. Of several MOVE only the latest may be kept, so
 * UP says once more where the finger was.
 *
 * BottomSheet with STYLE 1 is a panel along the lower edge, with 2 along the upper.
 * It takes the height it needs, and whatever is beside it can still be used.
 *
 * Later additions; a backend without them refuses to create the node:
 * KeyBar: up to five RowBtn along the lower edge, which a device may have keys
 * for right below. Without TEXT a place stays empty. With KEY a button stands for
 * that key: for the focus or the list if it is theirs, else for the application.
 * StepRow: a value, DETAIL, between a button for less and one for more. These and
 * the keys LEFT and RIGHT are STEP, the key SELECT is CLICK.
 * Visual: a moving picture of the sound now playing, drawn by the host. VALUE is
 * 0 for a spectrum, 1 for the wave. Blank without CART_UI_CAP_VISUAL.
 * ListView with STYLE 1, set while it has no children: its RowBtn are tiles, an
 * ICON with TEXT below. How many stand beside each other is the host's choice.
 * LEFT and RIGHT go from tile to tile, UP and DOWN from line to line. ICON names
 * an application; the first letter of TEXT stands in for one without.
 * TextInput: lines to write in, with a keyboard of the host below, only with
 * CART_UI_CAP_TOUCH. TEXT is what stands there at first. It sends nothing: ask with
 * GET_TEXT when a button of the application is pressed. STYLE 1 is for one line of
 * plain characters, such as a password: no pinyin, and every sign of ASCII.
 *
 * Text with FONT_PX is as high as the application says, for what belongs to a book.
 *
 * With CART_UI_CAP_STATUS_BAR the host keeps a bar of its own above every Screen,
 * and only then may FULL_SCREEN be used. The host remembers what the person chose
 * for each application; the property says what holds without a choice. GET_METRICS
 * and GET_SIZE of the Screen tell the room that is left. When it changes, the host
 * lays its own widgets out again and sends RESIZED: whoever draws into a Canvas or
 * an Image asks for the size and draws again. While a sheet is open the bar may
 * cover the upper edge of a full screen; nothing changes its size for that.
 *
 * SCENE says what the person is doing there, such as reading, for which a device may
 * have other uses for its keys. While a sheet or a card is open it does not count.
 *
 * Electronic paper keeps traces of earlier pictures, and clearing them blinks.
 * CLEAR_EVERY says when that suits the application. The host sees to it that it
 * happens now and then whatever was asked for. Elsewhere it means nothing. */
#include "cart_abi_wire.h"
#include "cart_scene.h"

#define CART_UI_SERVICE "ui.tree"
#define CART_UI_VERSION 1u

enum { CART_UI_OP_APPLY_BATCH = 1, CART_UI_OP_GET_METRICS = 2, CART_UI_OP_GET_SIZE = 3,
       CART_UI_OP_SURFACE = 4, CART_UI_OP_FULL_SCREEN = 5, CART_UI_OP_GET_TEXT = 6 };

/* SURFACE: an 8-byte header, then height raw rows including padding. Returns
 * one application-owned handle (u32). Pixels are copied before returning. */
#define CART_UI_SURFACE_HEAD_SIZE 8u
#define CART_UI_SURFACE_RESP_SIZE 4u
#define CART_UI_SURFACE_MAX_BYTES (256u * 1024u)

typedef struct {
    uint16_t width, height, stride;
    cart_pixel_fmt_t fmt;
    cart_refresh_hint_t hint;
} cart_ui_surface_head_t;

static inline void cart_ui_surface_head_encode(cart_wr_t *w, const cart_ui_surface_head_t *s)
{
    cart_wr_u16(w, s->width);
    cart_wr_u16(w, s->height);
    cart_wr_u16(w, s->stride);
    cart_wr_u8(w, (uint8_t)s->fmt);
    cart_wr_u8(w, (uint8_t)s->hint);
}

static inline cart_err_t cart_ui_surface_decode(const uint8_t *buf, size_t len, cart_ui_surface_head_t *s)
{
    if (!s || !buf || len < CART_UI_SURFACE_HEAD_SIZE) return CART_ERR_INVALID;
    cart_rd_t r = cart_rd_init(buf, len);
    s->width = cart_rd_u16(&r);
    s->height = cart_rd_u16(&r);
    s->stride = cart_rd_u16(&r);
    s->fmt = (cart_pixel_fmt_t)cart_rd_u8(&r);
    s->hint = (cart_refresh_hint_t)cart_rd_u8(&r);
    const size_t row = cart_pixel_row_bytes(s->width, s->fmt);
    const size_t bytes = (size_t)s->stride * s->height;
    if (!row || !s->height || s->stride < row || s->hint > CART_REFRESH_FULL ||
        bytes != len - CART_UI_SURFACE_HEAD_SIZE) return CART_ERR_INVALID;
    return bytes > CART_UI_SURFACE_MAX_BYTES ? CART_ERR_QUOTA : CART_OK;
}

#define CART_UI_BATCH_MAX 4096u
#define CART_UI_TEXT_MAX  1024u /* bytes of UTF-8, no NUL on the wire */
#define CART_UI_INDEX_END UINT32_MAX

typedef enum {
    CART_UI_CREATE = 1, CART_UI_SET_PROP = 2, CART_UI_REMOVE = 3, CART_UI_MOVE = 4,
    CART_UI_COMMIT = 5
} cart_ui_cmd_op_t;

typedef enum {
    CART_UI_SCREEN = 1, CART_UI_TOP_BAR = 2, CART_UI_COLUMN = 3, CART_UI_ROW = 4,
    CART_UI_BOTTOM_SHEET = 5, CART_UI_MODAL_CARD = 6,
    CART_UI_TEXT = 7, CART_UI_ROW_BTN = 8, CART_UI_SWITCH_ROW = 9, CART_UI_PILL_GROUP = 10,
    CART_UI_IMAGE = 11, CART_UI_CANVAS = 12,
    CART_UI_LIST_VIEW = 13,
    CART_UI_KEY_BAR = 14, CART_UI_STEP_ROW = 15, CART_UI_VISUAL = 16,
    CART_UI_PROGRESS = 17, /* a bar; VALUE 0..100 */
    CART_UI_TEXT_INPUT = 18
} cart_ui_kind_t;

typedef enum {
    CART_UI_PROP_TEXT       = 1,  /* UTF-8: label or title */
    CART_UI_PROP_DETAIL     = 2,  /* UTF-8: secondary text of a row */
    CART_UI_PROP_OPTIONS    = 3,  /* UTF-8: pill labels separated by '\n' */
    CART_UI_PROP_VALUE      = 4,  /* switch 0/1, selected pill index, per cent of a bar */
    CART_UI_PROP_SURFACE    = 5,  /* CART_TYPE_SURFACE handle, 0 clears */
    CART_UI_PROP_BLOB       = 6,  /* CART_TYPE_BLOB handle of an encoded image, 0 clears */
    CART_UI_PROP_ITEM_COUNT = 7,  /* list: logical number of items */
    CART_UI_PROP_PAGE_SIZE  = 8,  /* list: items asked for at a time, 1..64 */
    CART_UI_PROP_ITEM_INDEX = 9,  /* child of a list: the item it shows; list: the one it opens at */
    CART_UI_PROP_VISIBLE    = 10, /* 0/1, default 1 */
    CART_UI_PROP_ENABLED    = 11, /* 0/1, default 1 */
    CART_UI_PROP_GAP        = 12, /* logical pixels between children, up to 255 */
    CART_UI_PROP_PADDING    = 13, /* logical pixels, up to 255 */
    CART_UI_PROP_WEIGHT     = 14, /* share of free space in the parent, up to 255 */
    CART_UI_PROP_ALIGN      = 15, /* 0 start, 1 center, 2 end */
    CART_UI_PROP_STYLE      = 16, /* text: 0 body, 1 title, 2 caption; list: 0 rows, 1 tiles;
                                     bottom sheet: 0 over everything, 1 lower, 2 upper panel;
                                     text input: 1 plain characters */
    CART_UI_PROP_KEY        = 17, /* button in a key bar: CART_KEY_*, 0 = an ordinary CLICK */
    CART_UI_PROP_ICON       = 18, /* ID of the application whose icon a tile shows */
    CART_UI_PROP_FULL_SCREEN = 19, /* Screen: cart_ui_full_t, default CART_UI_FULL_NEVER */
    CART_UI_PROP_PAGE_KEYS   = 20, /* Screen: 0/1, means nothing any more: see SCENE */
    CART_UI_PROP_CLEAR_EVERY = 21, /* Screen: pictures, or CART_UI_CLEAR_*, default CART_UI_CLEAR_AUTO */
    CART_UI_PROP_TOUCH       = 22, /* Canvas: 0..2, see above, default 0 */
    CART_UI_PROP_FONT_PX     = 23, /* Text: 8..96, in place of the font of its STYLE */
    CART_UI_PROP_SCENE       = 24  /* Screen: ID of one of the scenes in the manifest, "" = none */
} cart_ui_prop_t;

typedef enum {
    CART_UI_FULL_NEVER = 0, /* the bar stays, whatever was chosen */
    CART_UI_FULL_FIRST = 1, /* full until the person chooses otherwise */
    CART_UI_FULL_LATER = 2  /* not before the person chooses it */
} cart_ui_full_t;

enum { /* or every nth picture, 1..254 */
    CART_UI_CLEAR_AUTO  = 0u,  /* after some, and then not before the person does something */
    CART_UI_CLEAR_ASKED = 255u /* with CART_REFRESH_QUALITY and CART_REFRESH_FULL alone */
};

/* One decoded record. Unused fields are zero. */
typedef struct {
    cart_ui_cmd_op_t op;
    uint32_t         node_id;
    uint32_t         parent_id; /* CREATE, MOVE */
    uint32_t         index;     /* MOVE */
    uint16_t         kind;      /* CREATE: cart_ui_kind_t */
    uint16_t         prop;      /* SET_PROP: cart_ui_prop_t */
    uint32_t         value;     /* SET_PROP numbers and handles, COMMIT hint */
    const uint8_t   *text;      /* SET_PROP text, borrowed, not terminated */
    uint16_t         text_len;
} cart_ui_cmd_t;

static inline bool cart_ui_prop_is_text(uint32_t prop)
{
    return (prop >= CART_UI_PROP_TEXT && prop <= CART_UI_PROP_OPTIONS) || prop == CART_UI_PROP_ICON ||
           prop == CART_UI_PROP_SCENE;
}

static inline bool cart_ui_value_ok(uint32_t prop, uint32_t value)
{
    switch (prop) {
    case CART_UI_PROP_VALUE:
    case CART_UI_PROP_GAP:
    case CART_UI_PROP_PADDING:
    case CART_UI_PROP_CLEAR_EVERY:
    case CART_UI_PROP_WEIGHT:     return value <= 255u;
    case CART_UI_PROP_SURFACE:
    case CART_UI_PROP_BLOB:
    case CART_UI_PROP_ITEM_COUNT:
    case CART_UI_PROP_ITEM_INDEX: return true;
    case CART_UI_PROP_PAGE_SIZE:  return value >= 1u && value <= 64u;
    case CART_UI_PROP_VISIBLE:
    case CART_UI_PROP_ENABLED:
    case CART_UI_PROP_PAGE_KEYS:  return value <= 1u;
    case CART_UI_PROP_ALIGN:
    case CART_UI_PROP_FULL_SCREEN:
    case CART_UI_PROP_TOUCH:
    case CART_UI_PROP_STYLE:      return value <= 2u;
    case CART_UI_PROP_KEY:        return value <= CART_KEY_RIGHT;
    case CART_UI_PROP_FONT_PX:    return value >= 8u && value <= 96u;
    default:                      return false;
    }
}

/* Rules that need the node's kind, for backends and for building batches. */
static inline bool cart_ui_is_container(uint32_t kind)
{
    return (kind >= CART_UI_SCREEN && kind <= CART_UI_MODAL_CARD) || kind == CART_UI_LIST_VIEW ||
           kind == CART_UI_KEY_BAR;
}

static inline bool cart_ui_prop_allowed(uint32_t kind, uint32_t prop)
{
    switch (prop) {
    case CART_UI_PROP_TEXT:
        return kind == CART_UI_TOP_BAR || kind == CART_UI_BOTTOM_SHEET ||
               kind == CART_UI_MODAL_CARD || (kind >= CART_UI_TEXT && kind <= CART_UI_PILL_GROUP) ||
               kind == CART_UI_STEP_ROW || kind == CART_UI_TEXT_INPUT;
    case CART_UI_PROP_DETAIL:
        return kind == CART_UI_ROW_BTN || kind == CART_UI_SWITCH_ROW || kind == CART_UI_STEP_ROW;
    case CART_UI_PROP_KEY:
    case CART_UI_PROP_ICON:       return kind == CART_UI_ROW_BTN;
    case CART_UI_PROP_OPTIONS:    return kind == CART_UI_PILL_GROUP;
    case CART_UI_PROP_VALUE:
        return kind == CART_UI_SWITCH_ROW || kind == CART_UI_PILL_GROUP || kind == CART_UI_VISUAL ||
               kind == CART_UI_PROGRESS;
    case CART_UI_PROP_SURFACE:    return kind == CART_UI_CANVAS || kind == CART_UI_IMAGE;
    case CART_UI_PROP_BLOB:       return kind == CART_UI_IMAGE;
    case CART_UI_PROP_ITEM_COUNT:
    case CART_UI_PROP_PAGE_SIZE:  return kind == CART_UI_LIST_VIEW;
    case CART_UI_PROP_GAP:
    case CART_UI_PROP_PADDING:    return cart_ui_is_container(kind);
    case CART_UI_PROP_ALIGN:
        return cart_ui_is_container(kind) || kind == CART_UI_TEXT;
    case CART_UI_PROP_STYLE:
        return kind == CART_UI_TEXT || kind == CART_UI_LIST_VIEW || kind == CART_UI_BOTTOM_SHEET ||
               kind == CART_UI_TEXT_INPUT;
    case CART_UI_PROP_TOUCH:      return kind == CART_UI_CANVAS;
    case CART_UI_PROP_FONT_PX:    return kind == CART_UI_TEXT;
    case CART_UI_PROP_FULL_SCREEN:
    case CART_UI_PROP_CLEAR_EVERY:
    case CART_UI_PROP_PAGE_KEYS:
    case CART_UI_PROP_SCENE:      return kind == CART_UI_SCREEN;
    case CART_UI_PROP_ITEM_INDEX:
    case CART_UI_PROP_VISIBLE:
    case CART_UI_PROP_ENABLED:
    case CART_UI_PROP_WEIGHT:     return kind != CART_UI_SCREEN;
    default:                      return false;
    }
}

/* Tree-pass check: enforces rules needing the node or parent kind. */
static inline bool cart_ui_node_value_ok(uint32_t kind, uint32_t parent_kind,
                                         uint32_t prop, uint32_t value)
{
    if (!cart_ui_prop_allowed(kind, prop) || !cart_ui_value_ok(prop, value)) return false;
    if (prop == CART_UI_PROP_VALUE && (kind == CART_UI_SWITCH_ROW || kind == CART_UI_VISUAL)) return value <= 1u;
    if (prop == CART_UI_PROP_VALUE && kind == CART_UI_PROGRESS) return value <= 100u;
    if (prop == CART_UI_PROP_STYLE && (kind == CART_UI_LIST_VIEW || kind == CART_UI_TEXT_INPUT)) return value <= 1u;
    if (prop == CART_UI_PROP_KEY) return parent_kind == CART_UI_KEY_BAR;
    if (prop == CART_UI_PROP_ITEM_INDEX) return kind == CART_UI_LIST_VIEW || parent_kind == CART_UI_LIST_VIEW;
    return true;
}

/* ---- Writing ---------------------------------------------------------- */

static inline void cart_ui_put_head(cart_wr_t *w, cart_ui_cmd_op_t op, size_t size, uint32_t node_id)
{
    cart_wr_u8(w, (uint8_t)op);
    cart_wr_u8(w, 0u);
    cart_wr_u16(w, (uint16_t)size);
    cart_wr_u32(w, node_id);
}

static inline void cart_ui_put_create(cart_wr_t *w, uint32_t node_id, cart_ui_kind_t kind,
                                      uint32_t parent_id)
{
    cart_ui_put_head(w, CART_UI_CREATE, 16u, node_id);
    cart_wr_u16(w, (uint16_t)kind);
    cart_wr_u16(w, 0u);
    cart_wr_u32(w, parent_id);
}

static inline void cart_ui_put_value(cart_wr_t *w, uint32_t node_id, cart_ui_prop_t prop,
                                     uint32_t value)
{
    cart_ui_put_head(w, CART_UI_SET_PROP, 16u, node_id);
    cart_wr_u16(w, (uint16_t)prop);
    cart_wr_u16(w, 4u);
    cart_wr_u32(w, value);
}

static inline void cart_ui_put_text(cart_wr_t *w, uint32_t node_id, cart_ui_prop_t prop,
                                    const char *text, size_t len)
{
    if (len > CART_UI_TEXT_MAX) {
        w->bad = true;
        return;
    }
    const size_t pad = (4u - len % 4u) % 4u;
    cart_ui_put_head(w, CART_UI_SET_PROP, 12u + len + pad, node_id);
    cart_wr_u16(w, (uint16_t)prop);
    cart_wr_u16(w, (uint16_t)len);
    cart_wr_bytes(w, text, len);
    cart_wr_zero(w, pad);
}

static inline void cart_ui_put_remove(cart_wr_t *w, uint32_t node_id)
{
    cart_ui_put_head(w, CART_UI_REMOVE, 8u, node_id);
}

static inline void cart_ui_put_move(cart_wr_t *w, uint32_t node_id, uint32_t parent_id,
                                    uint32_t index)
{
    cart_ui_put_head(w, CART_UI_MOVE, 16u, node_id);
    cart_wr_u32(w, parent_id);
    cart_wr_u32(w, index);
}

static inline void cart_ui_put_commit(cart_wr_t *w, cart_refresh_hint_t hint)
{
    cart_ui_put_head(w, CART_UI_COMMIT, 12u, 0u);
    cart_wr_u16(w, (uint16_t)hint);
    cart_wr_u16(w, 0u);
}

/* ---- Reading ---------------------------------------------------------- */

/* Decodes one record and checks everything that needs no tree. False latches
 * r->bad. Call while r->pos < r->len. */
static inline bool cart_ui_cmd_next(cart_rd_t *r, cart_ui_cmd_t *out)
{
    *out = (cart_ui_cmd_t){.op = CART_UI_COMMIT};
    const uint32_t op = cart_rd_u8(r);
    cart_rd_zero(r, 1u);
    const uint32_t size = cart_rd_u16(r);
    out->node_id = cart_rd_u32(r);
    if (r->bad || size < 8u || size % 4u != 0u) {
        r->bad = true;
        return false;
    }
    const uint8_t *data = cart_rd_take(r, size - 8u);
    if (r->bad) return false;
    cart_rd_t b = cart_rd_init(data, size - 8u);

    bool ok = true;
    switch (op) {
    case CART_UI_CREATE:
        out->op = CART_UI_CREATE;
        out->kind = cart_rd_u16(&b);
        cart_rd_zero(&b, 2u);
        out->parent_id = cart_rd_u32(&b);
        ok = out->kind >= CART_UI_SCREEN && out->kind <= CART_UI_TEXT_INPUT &&
             (out->kind == CART_UI_SCREEN) == (out->parent_id == 0u) &&
             out->parent_id != out->node_id;
        break;
    case CART_UI_SET_PROP: {
        out->op = CART_UI_SET_PROP;
        out->prop = cart_rd_u16(&b);
        const uint16_t len = cart_rd_u16(&b);
        if (cart_ui_prop_is_text(out->prop)) {
            out->text = cart_rd_take(&b, len);
            out->text_len = len;
            cart_rd_zero(&b, (4u - (size_t)len % 4u) % 4u);
            ok = !b.bad && len <= CART_UI_TEXT_MAX && (len == 0u || cart_utf8_valid(out->text, len));
        } else {
            out->value = cart_rd_u32(&b);
            ok = len == 4u && cart_ui_value_ok(out->prop, out->value);
        }
        break;
    }
    case CART_UI_REMOVE:
        out->op = CART_UI_REMOVE;
        break;
    case CART_UI_MOVE:
        out->op = CART_UI_MOVE;
        out->parent_id = cart_rd_u32(&b);
        out->index = cart_rd_u32(&b);
        ok = out->parent_id != 0u && out->parent_id != out->node_id;
        break;
    case CART_UI_COMMIT:
        out->value = cart_rd_u16(&b);
        cart_rd_zero(&b, 2u);
        ok = out->value <= CART_REFRESH_FULL;
        break;
    default:
        ok = false;
        break;
    }
    if (!ok || !cart_rd_done(&b) || (out->node_id == 0u) != (op == CART_UI_COMMIT)) r->bad = true;
    return !r->bad;
}

/* First pass of every backend: the whole batch is well formed and ends in its
 * only COMMIT. What depends on the current tree is the second pass. */
static inline cart_err_t cart_ui_batch_check(const uint8_t *buf, size_t len)
{
    if (len > CART_UI_BATCH_MAX) return CART_ERR_OVERFLOW;
    cart_rd_t r = cart_rd_init(buf, len);
    cart_ui_cmd_t c = {.op = CART_UI_CREATE};
    while (!r.bad && r.pos < r.len) {
        if (!cart_ui_cmd_next(&r, &c)) break;
        if (c.op == CART_UI_COMMIT && r.pos != r.len) return CART_ERR_INVALID;
    }
    return !r.bad && c.op == CART_UI_COMMIT ? CART_OK : CART_ERR_INVALID;
}

/* ---- Metrics & Layout Sizes ------------------------------------------- */

/* On a screen no higher than this, rows are one line: the detail stands at the
 * right, a list shows no page number, and an application should put what matters
 * without headings and wide margins. */
#define CART_UI_COMPACT_HEIGHT 240u

#define CART_UI_METRICS_SIZE   12u
#define CART_UI_SIZE_REQ_SIZE  4u
#define CART_UI_SIZE_RESP_SIZE 4u
#define CART_UI_FULL_SIZE      4u

enum { /* neither GRAY nor COLOR: monochrome */
    CART_UI_CAP_GRAY = 1u << 0, CART_UI_CAP_COLOR = 1u << 1, CART_UI_CAP_TOUCH = 1u << 2,
    CART_UI_CAP_KEYS = 1u << 3, CART_UI_CAP_FRONTLIGHT = 1u << 4, CART_UI_CAP_HAPTIC = 1u << 5,
    CART_UI_CAP_VISUAL = 1u << 6, CART_UI_CAP_STATUS_BAR = 1u << 7,
    CART_UI_CAP_SLOW = 1u << 8 /* electronic paper: show what changes by itself rarely */
};

typedef struct {
    uint16_t width;  /* logical pixels, without the bar of the host */
    uint16_t height;
    uint16_t dpi;
    uint32_t caps;
} cart_ui_metrics_t;

static inline void cart_ui_metrics_encode(cart_wr_t *w, const cart_ui_metrics_t *m)
{
    cart_wr_u16(w, m->width);
    cart_wr_u16(w, m->height);
    cart_wr_u16(w, m->dpi);
    cart_wr_u16(w, 0u);
    cart_wr_u32(w, m->caps);
}

/* Unknown capability bits are kept: a newer host may have more hardware. */
static inline bool cart_ui_metrics_decode(const uint8_t *buf, size_t len, cart_ui_metrics_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->width = cart_rd_u16(&r);
    out->height = cart_rd_u16(&r);
    out->dpi = cart_rd_u16(&r);
    cart_rd_zero(&r, 2u);
    out->caps = cart_rd_u32(&r);
    return cart_rd_done(&r) && out->width != 0u && out->height != 0u;
}

static inline void cart_ui_size_req_encode(cart_wr_t *w, uint32_t node_id)
{
    if (node_id == 0u) {
        w->bad = true;
        return;
    }
    cart_wr_u32(w, node_id);
}

static inline bool cart_ui_size_req_decode(const uint8_t *buf, size_t len, uint32_t *out_node_id)
{
    if (!out_node_id) return false;
    cart_rd_t r = cart_rd_init(buf, len);
    *out_node_id = cart_rd_u32(&r);
    return cart_rd_done(&r) && *out_node_id != 0u;
}

static inline void cart_ui_size_encode(cart_wr_t *w, uint16_t width, uint16_t height)
{
    if (width == 0u || height == 0u) {
        w->bad = true;
        return;
    }
    cart_wr_u16(w, width);
    cart_wr_u16(w, height);
}

static inline bool cart_ui_size_decode(const uint8_t *buf, size_t len,
                                       uint16_t *out_width, uint16_t *out_height)
{
    if (!out_width || !out_height) return false;
    cart_rd_t r = cart_rd_init(buf, len);
    *out_width = cart_rd_u16(&r);
    *out_height = cart_rd_u16(&r);
    return cart_rd_done(&r) && *out_width != 0u && *out_height != 0u;
}

/* The request with a choice, and every response. */
static inline bool cart_ui_full_decode(const uint8_t *buf, size_t len, bool *out_on)
{
    cart_rd_t r = cart_rd_init(buf, len);
    const uint32_t on = cart_rd_u32(&r);
    *out_on = on == 1u;
    return cart_rd_done(&r) && on <= 1u;
}

/* ---- Events ----------------------------------------------------------- */

/* CART_EV_UI: arg0 = node_id, arg1 = value, payload = kind:u16 reserved:u16,
 * for LIST_REQUEST_RANGE also start:u32 count:u32 (count > 0), for TOUCH x:i16 y:i16. */
typedef enum {
    CART_UI_EV_CLICK = 1,
    CART_UI_EV_LONG_PRESS = 2,
    CART_UI_EV_TOGGLE_CHANGED = 3,     /* value 0/1 */
    CART_UI_EV_PILL_SELECTED = 4,      /* value = index */
    CART_UI_EV_SWIPE_PAGE = 5,         /* value = -1 back, 1 forward */
    CART_UI_EV_SHEET_DISMISSED = 6,
    CART_UI_EV_LIST_REQUEST_RANGE = 7, /* only the latest range per list is kept */
    CART_UI_EV_STEP = 8,               /* value = -1 down, 1 up */
    CART_UI_EV_RESIZED = 9,            /* the Screen; only the latest is kept */
    CART_UI_EV_TOUCH = 10              /* value = cart_ui_touch_t; may lie outside the canvas */
} cart_ui_event_kind_t;

typedef enum {
    CART_UI_TOUCH_TAP = 1, CART_UI_TOUCH_HOLD = 2, CART_UI_TOUCH_DOWN = 3, CART_UI_TOUCH_MOVE = 4,
    CART_UI_TOUCH_UP = 5
} cart_ui_touch_t;

typedef struct {
    cart_ui_event_kind_t kind;
    uint32_t             node_id;
    int32_t              value;
    uint32_t             start; /* LIST_REQUEST_RANGE */
    uint32_t             count;
    int16_t              x, y;  /* TOUCH */
} cart_ui_event_t;

static inline bool cart_ui_event_value_ok(uint32_t kind, int32_t value)
{
    switch (kind) {
    case CART_UI_EV_TOGGLE_CHANGED: return value == 0 || value == 1;
    case CART_UI_EV_PILL_SELECTED:  return value >= 0 && value <= 255;
    case CART_UI_EV_TOUCH:          return value >= CART_UI_TOUCH_TAP && value <= CART_UI_TOUCH_UP;
    case CART_UI_EV_STEP:
    case CART_UI_EV_SWIPE_PAGE:     return value == -1 || value == 1;
    case CART_UI_EV_CLICK:
    case CART_UI_EV_LONG_PRESS:
    case CART_UI_EV_SHEET_DISMISSED:
    case CART_UI_EV_RESIZED:
    case CART_UI_EV_LIST_REQUEST_RANGE: return value == 0;
    default: return false;
    }
}

/* Backend side. Clicks never coalesce; range requests do, per list, sizes and MOVE. */
static inline cart_event_t cart_ui_event_encode(const cart_ui_event_t *e, uint16_t svc_id,
                                                uint32_t app_gen)
{
    const bool range = e->kind == CART_UI_EV_LIST_REQUEST_RANGE, touch = e->kind == CART_UI_EV_TOUCH;
    const bool latest = range || e->kind == CART_UI_EV_RESIZED || (touch && e->value == CART_UI_TOUCH_MOVE);
    cart_event_t ev = {
        .type = CART_EV_UI, .source_svc_id = svc_id, .target_app_gen = app_gen,
        .coalesce_key = latest ? e->node_id : 0u, .arg0 = e->node_id, .arg1 = e->value
    };
    cart_wr_t w = cart_wr_init(ev.payload, sizeof(ev.payload));
    cart_wr_u16(&w, (uint16_t)e->kind);
    cart_wr_u16(&w, 0u);
    if (range) {
        cart_wr_u32(&w, e->start);
        cart_wr_u32(&w, e->count);
    }
    if (touch) {
        cart_wr_u16(&w, (uint16_t)e->x);
        cart_wr_u16(&w, (uint16_t)e->y);
    }
    ev.payload_len = (uint16_t)w.len;
    return ev;
}

/* False for anything that is not a well-formed ui.tree event from svc_id. */
static inline bool cart_ui_event_decode(const cart_event_t *ev, uint16_t svc_id, cart_ui_event_t *out)
{
    *out = (cart_ui_event_t){.kind = CART_UI_EV_CLICK};
    if (ev->type != CART_EV_UI || ev->source_svc_id != svc_id || ev->arg0 == 0u ||
        ev->payload_len > CART_EVENT_INLINE_MAX) {
        return false;
    }
    cart_rd_t r = cart_rd_init(ev->payload, ev->payload_len);
    const uint16_t kind = cart_rd_u16(&r);
    cart_rd_zero(&r, 2u);
    if (r.bad || !cart_ui_event_value_ok(kind, ev->arg1)) return false;
    out->kind = (cart_ui_event_kind_t)kind;
    out->node_id = ev->arg0;
    out->value = ev->arg1;
    if (kind == CART_UI_EV_LIST_REQUEST_RANGE) {
        out->start = cart_rd_u32(&r);
        out->count = cart_rd_u32(&r);
        if (out->count == 0u || out->count > UINT32_MAX - out->start) return false;
    }
    if (kind == CART_UI_EV_TOUCH) {
        const uint16_t x = cart_rd_u16(&r), y = cart_rd_u16(&r);
        memcpy(&out->x, &x, sizeof(out->x));
        memcpy(&out->y, &y, sizeof(out->y));
    }
    return cart_rd_done(&r);
}

#endif /* CARTOS_UI_V1_H */
