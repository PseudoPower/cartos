#include "ui_surface.h"
#include "ui_lvgl_priv.h"

#include <string.h>

#define NO_NODE UINT32_MAX
enum { FONT_BODY = 0, FONT_TITLE = 1, FONT_CAPTION = 2, FONT_NAME = 3 /* of an icon, and the status bar */, FONT_COUNT = 4 };
enum { LONG_PRESS_MS = 500, REPEAT_MS = 200, LEVEL_MS = 1200, PICTURE_MS = 40, LOOK_MS = 200, ITEMS_MS = 300 };

typedef struct {
    uint32_t id;
    uint32_t parent;
    uint32_t item_index;
    uint32_t item_count;
    uint8_t  kind;
    uint8_t  page_size; /* list, 0 = as many as fit */
    uint8_t  value;
    uint8_t  weight;
    bool     visible;
    bool     enabled;
    bool     has_index;
    bool     in_bar;    /* a button made for a key bar */
    bool     tiles;     /* list of tiles */
    bool     tile;      /* a button made for one */
    uint8_t  clear_every; /* Screen */
    uint8_t  key;       /* CART_KEY_* it stands for, 0 = none */
    uint8_t  touch;     /* Canvas, CART_UI_PROP_TOUCH */
    uint8_t  panel;     /* sheet beside which the rest can be used: 1 below, 2 above */
    uint16_t pills;
    uint16_t text_len[3]; /* TEXT, DETAIL, OPTIONS */
    const cart_surface_desc_t *surface; /* one reference held, in the live tree only */

    /* Widgets, in the live tree only. */
    lv_obj_t    *obj;    /* whole node; for sheets the backdrop */
    lv_obj_t    *body;   /* parent of the children */
    lv_obj_t    *label;
    lv_obj_t    *detail;
    lv_obj_t    *extra;  /* switch track, pill row, list footer, digit of a key, button for less */
    lv_obj_t    *letter; /* tile without an icon; button for more */
    union {
        uil_image_t *image;
        uil_input_t *input; /* input_of() */
        uil_font_t  *own;   /* Text with FONT_PX */
    };

    /* List position. */
    uint32_t first;
    uint32_t last_item;  /* had the focus */
    uint32_t rows;       /* items shown at a time, 0 before the first layout */
    uint32_t cols;       /* tiles beside each other */
    uint32_t asked_first, asked_rows, asked_count;
    bool     ask;        /* request not delivered yet */
} node_t;

typedef struct {
    node_t   node[CART_UI_LVGL_NODES]; /* siblings keep their display order */
    uint32_t count;
    size_t   estimate;
    char     scene[CART_SCENE_ID_MAX]; /* of the Screen */
} tree_t;

/* Where the keys go. In a list it is an item, whose row may still be on its way. */
typedef struct {
    uint32_t layer; /* sheet in front, 0 = the screen */
    uint32_t node;  /* 0 = none */
    uint32_t list;  /* 0 = not in a list */
    uint32_t item;
    bool     chosen; /* by the person; until then the best there is */
} focus_t;

struct cart_ui_lvgl {
    cart_ui_lvgl_cfg_t cfg;
    cart_host_t       *host;
    uint16_t           svc_id;
    tree_t             tree;
    tree_t             trial;
    cart_mem_ticket_t  ticket; /* the application's widgets, 0 = none */

    lv_display_t      *display;
    uil_surfaces_t     surfaces;
    uil_font_t         font[FONT_COUNT];
    lv_obj_t          *notice;
    lv_obj_t          *level;     /* NULL = not shown */
    uint64_t           level_until;
    lv_obj_t          *battery;   /* NULL = none. Last in the bar, if there is one */
    lv_obj_t          *bar;       /* of the status, NULL = none */
    lv_obj_t          *network;   /* in it, hidden unless there is a radio */
    cart_ui_lvgl_network_t radio;
    lv_obj_t          *clock, *play, *playing; /* in it */
    int32_t            minute;    /* shown by the clock, -1 = none */
    int32_t            room;      /* height the application knows of, 0 = none yet */
    bool               resized;   /* not told yet */
    enum { CHOICE_UNREAD = 0, CHOICE_NONE, CHOICE_BAR, CHOICE_FULL } choice; /* of the person for this application */
    uil_visual_t      *visual;    /* NULL without the sound */
    uint64_t           picture_at;
    bool               stale;     /* LVGL has drawn over the picture */
    bool               asleep;
    uint8_t           *buffers;
    bool               dirty;
    uint64_t           items_by;  /* a list has asked for its items: drawn with them, or then. 0 = not waiting */
    cart_refresh_hint_t hint;

    int32_t text_h, row_h; /* of a line with a detail below, and of whatever a finger presses */
    int32_t pad, footer_h, bar_h, line, radius; /* line: borders */
    int32_t glyph, tile; /* sides of an icon and of the tile around it */
    bool    compact, keys;
    focus_t focus;
    focus_t below; /* of the screen, while a sheet is in front */

    struct {
        bool     down, moved, long_sent;
        bool     told;  /* the application hears of every move */
        uint8_t  mode;  /* CART_UI_PROP_TOUCH when it came down */
        uint32_t node;  /* pressed, 0 = none */
        uint32_t pill;  /* or button of a step row, 0 for less and 1 for more */
        int32_t  x, y, x0, y0;
        uint64_t since_us;
    } touch;
};

/* LVGL's tick callback has no context. */
static cart_sys_hal_t tick_sys;
static uint32_t tick_ms(void) { return (uint32_t)(tick_sys.now_us(tick_sys.ctx) / 1000u); }

static const lv_color_t BLACK = {.red = 0, .green = 0, .blue = 0};
static const lv_color_t WHITE = {.red = 255, .green = 255, .blue = 255};
static const lv_color_t FAINT = {.red = 221, .green = 221, .blue = 221};
static const lv_color_t DUSK = {.red = 96, .green = 96, .blue = 96};
static const lv_color_t DIM = {.red = 136, .green = 136, .blue = 136};

/* Something less important than the rest: grey, where the panel shows it well. */
static lv_color_t lesser(const cart_ui_lvgl_t *ui, lv_color_t c) { return ui->cfg.two_tone ? BLACK : c; }

/* In black and white a control that is off has its text struck through. */
static void paint_label(const cart_ui_lvgl_t *ui, lv_obj_t *l, lv_color_t c, bool up)
{
    lv_obj_set_style_text_color(l, up || ui->cfg.two_tone ? c : DIM, 0);
    if (ui->cfg.two_tone) lv_obj_set_style_text_decor(l, up ? LV_TEXT_DECOR_NONE : LV_TEXT_DECOR_STRIKETHROUGH, 0);
}

/* ---- Tree, shared by the trial and the real run ---- */

static uint32_t find(const tree_t *t, uint32_t id)
{
    uint32_t i = 0u;
    while (i < t->count && t->node[i].id != id) ++i;
    return i < t->count ? i : NO_NODE;
}

static bool is_sheet(uint32_t kind) { return kind == CART_UI_BOTTOM_SHEET || kind == CART_UI_MODAL_CARD; }

static uil_input_t *input_of(const node_t *n) { return n->kind == CART_UI_TEXT_INPUT ? n->input : NULL; }

/* In front of everything else, which is out of reach then. */
static bool is_cover(const node_t *n) { return is_sheet(n->kind) && n->panel == 0u; }

static bool is_control(uint32_t kind)
{
    return (kind >= CART_UI_ROW_BTN && kind <= CART_UI_PILL_GROUP) || kind == CART_UI_STEP_ROW;
}

static bool is_inside(const tree_t *t, uint32_t id, uint32_t ancestor)
{
    while (id != 0u && id != ancestor) {
        const uint32_t i = find(t, id);
        id = i != NO_NODE ? t->node[i].parent : 0u;
    }
    return id == ancestor;
}

static bool all_up(const tree_t *t, const node_t *n, bool enabled)
{
    for (;;) {
        if (enabled ? !n->enabled : !n->visible) return false;
        const uint32_t p = find(t, n->parent);
        if (p == NO_NODE) return true;
        n = &t->node[p];
    }
}

/* Upper bounds for LVGL 9.5 on a 64-bit machine, where pointers cost most.
 * test_ui_lvgl compares them with reality. */
static size_t node_cost(const node_t *n)
{
    static const uint16_t base[CART_UI_TEXT_INPUT + 1] = {
        [CART_UI_SCREEN] = 600u, [CART_UI_TOP_BAR] = 1100u, [CART_UI_COLUMN] = 500u,
        [CART_UI_ROW] = 500u, [CART_UI_BOTTOM_SHEET] = 1600u, [CART_UI_MODAL_CARD] = 1600u,
        [CART_UI_TEXT] = 600u + 2u * sizeof(uil_font_t), [CART_UI_ROW_BTN] = 1700u, [CART_UI_SWITCH_ROW] = 2400u,
        [CART_UI_PILL_GROUP] = 1400u, [CART_UI_IMAGE] = 600u, [CART_UI_CANVAS] = 600u,
        [CART_UI_LIST_VIEW] = 1300u, [CART_UI_KEY_BAR] = 500u, [CART_UI_STEP_ROW] = 3000u,
        [CART_UI_VISUAL] = 600u, [CART_UI_PROGRESS] = 1100u, [CART_UI_TEXT_INPUT] = 4000u
    };
    const size_t own = n->in_bar ? 1300u : n->tile ? 2400u : base[n->kind];
    return own + n->text_len[0] + n->text_len[1] + n->text_len[2] + 650u * (size_t)n->pills;
}

static uint32_t items_in(const tree_t *t, const node_t *list);

/* ---- Widgets ---- */

static lv_obj_t *box(lv_obj_t *parent, uint32_t id)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_flag(o, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE |
                                          LV_OBJ_FLAG_CLICK_FOCUSABLE | LV_OBJ_FLAG_GESTURE_BUBBLE));
    lv_obj_set_user_data(o, (void *)(uintptr_t)id);
    return o;
}

static lv_obj_t *flex(lv_obj_t *parent, uint32_t id, lv_flex_flow_t flow)
{
    lv_obj_t *o = box(parent, id);
    lv_obj_set_flex_flow(o, flow);
    return o;
}

static lv_obj_t *label(const cart_ui_lvgl_t *ui, lv_obj_t *parent, uint32_t font)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text_static(l, "");
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_font(l, &ui->font[font].lv, 0);
    return l;
}

static void fill(lv_obj_t *o, lv_color_t c)
{
    lv_obj_set_style_bg_color(o, c, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
}

static void border(lv_obj_t *o, int32_t width, lv_border_side_t side)
{
    lv_obj_set_style_border_width(o, width, 0);
    lv_obj_set_style_border_side(o, side, 0);
}

static void set_hidden(lv_obj_t *o, bool hidden)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) == hidden) return;
    if (hidden) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void draw_image(lv_event_t *e)
{
    lv_area_t at;
    lv_obj_get_coords(lv_event_get_target_obj(e), &at);
    uil_image_draw((const uil_image_t *)lv_event_get_user_data(e), lv_event_get_layer(e), &at);
}

static void frame(const cart_ui_lvgl_t *ui, lv_obj_t *o)
{
    border(o, ui->line, LV_BORDER_SIDE_FULL);
    lv_obj_set_style_border_color(o, BLACK, 0);
    if (ui->radius != 0) lv_obj_set_style_radius(o, ui->radius, 0);
}

static void make_row(const cart_ui_lvgl_t *ui, const node_t *n)
{
    lv_obj_set_size(n->obj, LV_PCT(100), ui->row_h);
    lv_obj_set_style_pad_hor(n->obj, ui->pad, 0);
    lv_obj_set_flex_align(n->obj, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (!ui->compact) {
        border(n->obj, 1, LV_BORDER_SIDE_BOTTOM);
        lv_obj_set_style_border_color(n->obj, lesser(ui, FAINT), 0);
    }
    lv_obj_add_flag(n->obj, LV_OBJ_FLAG_CLICKABLE);
}

/* Title and detail of a row, taking the space its control leaves. */
static void row_texts(const cart_ui_lvgl_t *ui, node_t *n)
{
    make_row(ui, n);
    lv_obj_t *texts = flex(n->obj, n->id, ui->compact ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_height(texts, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(texts, 1);
    n->label = label(ui, texts, FONT_BODY);
    lv_label_set_long_mode(n->label, LV_LABEL_LONG_MODE_CLIP);
    n->detail = label(ui, texts, FONT_CAPTION);
    lv_label_set_long_mode(n->detail, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_style_text_color(n->detail, lesser(ui, DIM), 0);
    if (ui->compact) {
        lv_obj_set_flex_grow(n->label, 1);
        lv_obj_set_width(n->detail, LV_SIZE_CONTENT);
        lv_obj_set_style_max_width(n->detail, LV_PCT(70), 0);
    }
    set_hidden(n->detail, true);
}

/* A button over a key: the digit on the key and a word. */
static void make_soft_key(const cart_ui_lvgl_t *ui, node_t *n, uint32_t nth)
{
    lv_obj_set_size(n->obj, 1, LV_PCT(100));
    lv_obj_set_flex_grow(n->obj, 1);
    lv_obj_set_flex_align(n->obj, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(n->obj, ui->line, 0);
    lv_obj_add_flag(n->obj, LV_OBJ_FLAG_CLICKABLE);
    fill(n->obj, ui->cfg.two_tone ? WHITE : FAINT);
    if (!ui->compact || ui->cfg.two_tone) border(n->obj, ui->line, LV_BORDER_SIDE_FULL);
    if (ui->cfg.first_soft_key != 0u) {
        const char digit[2] = {(char)(ui->cfg.first_soft_key + nth), '\0'};
        n->extra = label(ui, n->obj, FONT_CAPTION);
        lv_obj_set_width(n->extra, LV_SIZE_CONTENT);
        lv_obj_set_style_text_color(n->extra, DUSK, 0);
        lv_label_set_text(n->extra, digit);
    }
    n->label = label(ui, n->obj, FONT_BODY);
    lv_obj_set_width(n->label, LV_SIZE_CONTENT);
}

static void draw_visual(lv_event_t *e) { ((cart_ui_lvgl_t *)lv_event_get_user_data(e))->stale = true; }

/* The node a widget belongs to. Nodes move in memory, widgets do not. */
static const node_t *node_of(const cart_ui_lvgl_t *ui, lv_event_t *e)
{
    const uint32_t i = find(&ui->tree, (uint32_t)(uintptr_t)lv_obj_get_user_data(lv_event_get_target_obj(e)));
    return i != NO_NODE ? &ui->tree.node[i] : NULL;
}

/* A minus or a plus, in the colour texts have there. */
static void draw_step(lv_event_t *e)
{
    const cart_ui_lvgl_t *ui = (const cart_ui_lvgl_t *)lv_event_get_user_data(e);
    const node_t *n = node_of(ui, e);
    lv_obj_t *o = lv_event_get_target_obj(e);
    if (!n) return;
    lv_area_t at;
    lv_obj_get_coords(o, &at);
    const int32_t w = lv_area_get_width(&at), h = lv_area_get_height(&at), thick = ui->compact ? 1 : ui->line * 2;
    int32_t side = ui->compact ? w / 2 : w * 3 / 10;
    side += (side ^ thick) & 1; /* so that the strokes cross in the middle */
    const int32_t x = at.x1 + (w - side) / 2, y = at.y1 + (h - thick) / 2, in = (side - thick) / 2;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_obj_get_style_text_color(o, LV_PART_MAIN);
    const lv_area_t flat = {x, y, x + side - 1, y + thick - 1};
    lv_draw_rect(lv_event_get_layer(e), &d, &flat);
    if (o != n->letter) return;
    const lv_area_t upright = {x + in, y - in, x + in + thick - 1, y - in + side - 1};
    lv_draw_rect(lv_event_get_layer(e), &d, &upright);
}

static lv_obj_t *step_button(cart_ui_lvgl_t *ui, const node_t *n)
{
    lv_obj_t *o = box(n->obj, n->id);
    const int32_t side = ui->compact ? ui->row_h - 2 : ui->row_h;
    lv_obj_set_size(o, side, ui->compact ? side : LV_PCT(100));
    frame(ui, o);
    lv_obj_add_event_cb(o, draw_step, LV_EVENT_DRAW_MAIN, ui);
    return o;
}

/* Title, less, value, more. The value has a width of its own, so the buttons stay where they are. */
static void make_steps(cart_ui_lvgl_t *ui, node_t *n)
{
    make_row(ui, n);
    if (!ui->compact) {
        lv_obj_set_height(n->obj, ui->row_h + ui->pad);
        lv_obj_set_style_pad_ver(n->obj, ui->pad / 2, 0);
    }
    n->label = label(ui, n->obj, FONT_BODY);
    lv_label_set_long_mode(n->label, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_flex_grow(n->label, 1);
    n->extra = step_button(ui, n);
    n->detail = label(ui, n->obj, FONT_BODY);
    lv_obj_set_width(n->detail, LV_SIZE_CONTENT);
    lv_obj_set_style_min_width(n->detail, ui->font[FONT_BODY].lv.line_height * 7 / 2, 0);
    lv_obj_set_style_text_align(n->detail, LV_TEXT_ALIGN_CENTER, 0);
    set_hidden(n->detail, true);
    n->letter = step_button(ui, n);
}

/* One dot for each page of tiles, the one in front filled. */
static void draw_dots(lv_event_t *e)
{
    const cart_ui_lvgl_t *ui = (const cart_ui_lvgl_t *)lv_event_get_user_data(e);
    const node_t *n = node_of(ui, e);
    if (!n || n->rows == 0u) return;
    const uint32_t total = items_in(&ui->tree, n);
    const int32_t pages = (int32_t)((total + n->rows - 1u) / n->rows);
    lv_area_t at;
    lv_obj_get_coords(lv_event_get_target_obj(e), &at);
    const int32_t side = ui->compact ? 4 : ui->pad * 2 / 3, step = side * 2;
    const int32_t width = pages * step - side;
    if (pages < 2 || width > lv_area_get_width(&at)) return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.border_width = ui->compact ? 1 : 2;
    d.border_color = BLACK;
    const int32_t x = (at.x1 + at.x2 + 1 - width) / 2, y = (at.y1 + at.y2 + 1 - side) / 2;
    for (int32_t i = 0; i < pages; ++i) {
        d.bg_color = i == (int32_t)(n->first / n->rows) ? BLACK : WHITE;
        const lv_area_t dot = {x + i * step, y, x + i * step + side - 1, y + side - 1};
        lv_draw_rect(lv_event_get_layer(e), &d, &dot);
    }
}

static void draw_icon(lv_event_t *e)
{
    const cart_ui_lvgl_t *ui = (const cart_ui_lvgl_t *)lv_event_get_user_data(e);
    const node_t *n = node_of(ui, e);
    if (!n || !n->image) return;
    lv_area_t at;
    lv_obj_get_coords(lv_event_get_target_obj(e), &at);
    lv_area_move(&at, (ui->tile - ui->glyph) / 2, (ui->tile - ui->glyph) / 2);
    uil_image_draw(n->image, lv_event_get_layer(e), &at);
}

/* A framed square with the icon, the name below. settle_list() gives it its place. */
static void make_tile(cart_ui_lvgl_t *ui, node_t *n)
{
    lv_obj_add_flag(n->obj, LV_OBJ_FLAG_CLICKABLE);
    n->extra = box(n->obj, n->id);
    lv_obj_set_size(n->extra, ui->tile, ui->tile);
    lv_obj_set_style_radius(n->extra, ui->tile * 9 / 40, 0);
    border(n->extra, ui->line, LV_BORDER_SIDE_FULL);
    lv_obj_set_align(n->extra, LV_ALIGN_TOP_MID);
    n->image = (uil_image_t *)lv_malloc(sizeof(*n->image));
    LV_ASSERT_MALLOC(n->image);
    uil_image_set(n->image, NULL);
    lv_obj_add_event_cb(n->extra, draw_icon, LV_EVENT_DRAW_MAIN, ui);
    n->letter = label(ui, n->extra, FONT_TITLE);
    lv_obj_set_width(n->letter, LV_SIZE_CONTENT);
    lv_obj_center(n->letter);
    n->label = label(ui, n->obj, FONT_NAME);
    lv_label_set_long_mode(n->label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(n->label, ui->font[FONT_NAME].lv.line_height);
    lv_obj_set_style_text_align(n->label, LV_TEXT_ALIGN_CENTER, 0);
}

static void paint_tile(const cart_ui_lvgl_t *ui, const node_t *n, bool lit, bool up)
{
    fill(n->extra, lit ? BLACK : WHITE);
    paint_label(ui, n->letter, lit ? WHITE : BLACK, up || lit);
    paint_label(ui, n->label, BLACK, up);
    if (n->image->reversed != lit) lv_obj_invalidate(n->extra);
    n->image->reversed = lit;
}

static void paint_step(lv_obj_t *button, bool lit, bool row_lit)
{
    fill(button, lit ? BLACK : WHITE);
    lv_obj_set_style_text_color(button, lit ? WHITE : BLACK, 0);
    lv_obj_set_style_border_color(button, row_lit ? WHITE : BLACK, 0);
}

/* A row or button, in reverse when lit. */
static void paint_control(const cart_ui_lvgl_t *ui, const node_t *n, bool lit)
{
    const bool step = n->kind == CART_UI_STEP_ROW;
    paint_label(ui, n->label, lit ? WHITE : BLACK, lit || all_up(&ui->tree, n, true));
    fill(n->obj, lit ? BLACK : WHITE);
    lv_obj_set_style_bg_opa(n->obj, lit ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    if (n->detail) {
        const lv_color_t other = lit ? FAINT : DIM, plain = lit ? WHITE : BLACK;
        lv_obj_set_style_text_color(n->detail, step || ui->cfg.two_tone ? plain : other, 0);
    }
    if (step) {
        paint_step(n->extra, lit, lit);
        paint_step(n->letter, lit, lit);
    } else if (n->extra) {
        lv_obj_set_style_border_color(n->extra, lit ? WHITE : BLACK, 0);
    }
}

/* Colours of texts and of the focus, which is in reverse. */
static void paint(const cart_ui_lvgl_t *ui, const node_t *n)
{
    const bool focused = ui->focus.node == n->id;
    if (n->tile) {
        paint_tile(ui, n, focused, all_up(&ui->tree, n, true));
    } else if (ui->keys && is_control(n->kind) && !n->in_bar) {
        paint_control(ui, n, focused);
    } else if (n->label && n->kind != CART_UI_SCREEN) {
        paint_label(ui, n->label, BLACK, all_up(&ui->tree, n, true));
    }
}

static void show_switch(const cart_ui_lvgl_t *ui, const node_t *n)
{
    lv_obj_t *knob = lv_obj_get_child(n->extra, 0);
    const bool on = n->value != 0u;
    fill(n->extra, on ? BLACK : WHITE);
    fill(knob, on ? WHITE : BLACK);
    lv_obj_align(knob, on ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, on ? -ui->pad / 4 : ui->pad / 4, 0);
}

static void show_pills(const node_t *n)
{
    for (uint32_t i = 0u; i < n->pills; ++i) {
        lv_obj_t *p = lv_obj_get_child(n->extra, (int32_t)i);
        fill(p, i == n->value ? BLACK : WHITE);
        lv_obj_set_style_text_color(p, i == n->value ? WHITE : BLACK, 0);
    }
}

static void make_sheet(const cart_ui_lvgl_t *ui, node_t *n, lv_obj_t *root)
{
    const bool bottom = n->kind == CART_UI_BOTTOM_SHEET;
    n->obj = box(root, n->id); /* on the root, so it covers everything wherever it was created */
    lv_obj_set_size(n->obj, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(n->obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(n->obj, BLACK, 0);
    lv_obj_set_style_bg_opa(n->obj, ui->cfg.two_tone ? LV_OPA_TRANSP : LV_OPA_30, 0);
    n->body = flex(n->obj, 0u, LV_FLEX_FLOW_COLUMN); /* id 0: swallows taps beside the controls */
    lv_obj_add_flag(n->body, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(n->body, bottom ? LV_PCT(100) : LV_PCT(86), LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(n->body, LV_PCT(85), 0);
    lv_obj_align(n->body, bottom ? LV_ALIGN_BOTTOM_MID : LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_pad_all(n->body, ui->pad, 0);
    lv_obj_set_style_pad_row(n->body, ui->pad / 2, 0);
    fill(n->body, WHITE);
    border(n->body, ui->line, bottom ? LV_BORDER_SIDE_TOP : LV_BORDER_SIDE_FULL);
    n->label = label(ui, n->body, FONT_TITLE);
    set_hidden(n->label, true);
}

static void set_panel(const cart_ui_lvgl_t *ui, const node_t *n)
{
    const bool panel = n->panel != 0u, top = n->panel == 2u;
    if (panel) lv_obj_remove_flag(n->obj, LV_OBJ_FLAG_CLICKABLE);
    else lv_obj_add_flag(n->obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_height(n->obj, panel ? LV_SIZE_CONTENT : LV_PCT(100));
    lv_obj_set_style_bg_opa(n->obj, panel || ui->cfg.two_tone ? LV_OPA_TRANSP : LV_OPA_30, 0);
    lv_obj_set_align(n->obj, panel && !top ? LV_ALIGN_BOTTOM_MID : LV_ALIGN_TOP_MID);
    lv_obj_set_align(n->body, panel ? LV_ALIGN_TOP_MID : LV_ALIGN_BOTTOM_MID);
    lv_obj_set_style_max_height(n->body, panel ? LV_COORD_MAX : LV_PCT(85), 0);
    border(n->body, ui->line, top ? LV_BORDER_SIDE_BOTTOM : LV_BORDER_SIDE_TOP);
}

/* Takes what is left of a column without being told. */
static bool grows(uint32_t kind)
{
    return kind == CART_UI_CANVAS || kind == CART_UI_LIST_VIEW || kind == CART_UI_VISUAL || kind == CART_UI_TEXT_INPUT;
}

static void build(cart_ui_lvgl_t *ui, node_t *n, const node_t *parent)
{
    lv_obj_t *at = parent ? parent->body : NULL;
    const bool in_row = parent && (parent->kind == CART_UI_ROW || parent->kind == CART_UI_TOP_BAR);
    lv_obj_t *root = lv_display_get_screen_active(ui->display);
    switch (n->kind) {
    case CART_UI_SCREEN:
        n->obj = flex(root, n->id, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_size(n->obj, LV_PCT(100), LV_PCT(100));
        break;
    case CART_UI_COLUMN:
    case CART_UI_ROW:
        n->obj = flex(at, n->id, n->kind == CART_UI_ROW ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
        lv_obj_set_size(n->obj, in_row ? LV_SIZE_CONTENT : LV_PCT(100), LV_SIZE_CONTENT);
        if (n->kind == CART_UI_ROW) {
            if (!ui->compact) lv_obj_set_style_pad_column(n->obj, ui->pad / 2, 0);
            lv_obj_set_flex_align(n->obj, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        }
        break;
    case CART_UI_TOP_BAR:
        n->obj = flex(at, n->id, LV_FLEX_FLOW_ROW);
        lv_obj_set_size(n->obj, LV_PCT(100), ui->compact ? ui->text_h : LV_SIZE_CONTENT);
        if (!ui->compact) lv_obj_set_style_pad_ver(n->obj, ui->pad / 2, 0); /* higher with buttons in it */
        lv_obj_set_style_pad_hor(n->obj, ui->pad, 0);
        lv_obj_set_flex_align(n->obj, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        border(n->obj, ui->line, LV_BORDER_SIDE_BOTTOM);
        n->label = label(ui, n->obj, FONT_TITLE);
        lv_label_set_long_mode(n->label, LV_LABEL_LONG_MODE_CLIP);
        lv_obj_set_flex_grow(n->label, 5); /* the title before its buttons */
        break;
    case CART_UI_BOTTOM_SHEET:
    case CART_UI_MODAL_CARD:
        make_sheet(ui, n, root);
        break;
    case CART_UI_TEXT:
        n->obj = n->label = label(ui, at, FONT_BODY);
        lv_obj_set_user_data(n->obj, (void *)(uintptr_t)n->id);
        if (in_row) lv_obj_set_width(n->obj, LV_SIZE_CONTENT);
        lv_obj_set_style_max_width(n->obj, LV_PCT(100), 0);
        break;
    case CART_UI_ROW_BTN:
        n->obj = n->tile ? box(at, n->id) : flex(at, n->id, LV_FLEX_FLOW_ROW);
        if (n->in_bar) {
            make_soft_key(ui, n, (uint32_t)lv_obj_get_index(n->obj));
            break;
        }
        if (n->tile) {
            make_tile(ui, n);
            break;
        }
        row_texts(ui, n);
        if (in_row) { /* beside others */
            lv_obj_set_width(n->obj, LV_SIZE_CONTENT);
            lv_obj_set_flex_grow(n->obj, parent->kind == CART_UI_TOP_BAR ? 2 : 1);
        }
        if (in_row || (!ui->compact && parent && parent->kind != CART_UI_LIST_VIEW)) {
            lv_obj_set_style_text_align(n->obj, LV_TEXT_ALIGN_CENTER, 0);
            frame(ui, n->obj);
        }
        break;
    case CART_UI_SWITCH_ROW: {
        n->obj = flex(at, n->id, LV_FLEX_FLOW_ROW);
        row_texts(ui, n);
        const int32_t h = ui->pad * 2;
        n->extra = box(n->obj, n->id);
        lv_obj_set_size(n->extra, h * 2, h);
        lv_obj_set_style_radius(n->extra, h / 2, 0);
        border(n->extra, ui->line, LV_BORDER_SIDE_FULL);
        lv_obj_t *knob = box(n->extra, n->id);
        lv_obj_set_size(knob, h - ui->pad / 2 - 2 * ui->line, h - ui->pad / 2 - 2 * ui->line);
        lv_obj_set_style_radius(knob, h / 2, 0);
        show_switch(ui, n);
        break;
    }
    case CART_UI_PILL_GROUP:
        /* The title above the pills, or before them where there is room. */
        n->obj = flex(at, n->id, ui->compact ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
        lv_obj_set_size(n->obj, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(n->obj, ui->pad, 0);
        lv_obj_set_style_pad_ver(n->obj, ui->pad / 2, 0);
        lv_obj_set_style_pad_gap(n->obj, ui->pad / 2, 0);
        n->label = label(ui, n->obj, ui->compact ? FONT_CAPTION : FONT_BODY);
        set_hidden(n->label, true);
        n->extra = flex(n->obj, n->id, LV_FLEX_FLOW_ROW);
        lv_obj_set_size(n->extra, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_pad_column(n->extra, ui->pad / 2, 0);
        if (ui->compact) break;
        lv_obj_set_flex_align(n->obj, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_width(n->label, LV_SIZE_CONTENT);
        lv_obj_set_style_min_width(n->label, ui->font[FONT_BODY].lv.line_height * 2, 0);
        lv_obj_set_style_max_width(n->label, LV_PCT(40), 0);
        lv_obj_set_width(n->extra, 1);
        lv_obj_set_flex_grow(n->extra, 1);
        break;
    case CART_UI_IMAGE:
    case CART_UI_CANVAS:
        n->obj = box(at, n->id);
        lv_obj_set_size(n->obj, n->kind == CART_UI_CANVAS ? LV_PCT(100) : 1, 1);
        lv_obj_add_flag(n->obj, LV_OBJ_FLAG_CLICKABLE);
        n->image = (uil_image_t *)lv_malloc(sizeof(*n->image));
        LV_ASSERT_MALLOC(n->image);
        uil_image_set(n->image, NULL);
        lv_obj_add_event_cb(n->obj, draw_image, LV_EVENT_DRAW_MAIN, n->image);
        break;
    case CART_UI_STEP_ROW:
        n->obj = flex(at, n->id, LV_FLEX_FLOW_ROW);
        make_steps(ui, n);
        break;
    case CART_UI_KEY_BAR:
        n->obj = flex(at, n->id, LV_FLEX_FLOW_ROW);
        lv_obj_set_size(n->obj, LV_PCT(100), ui->row_h + ui->line);
        lv_obj_set_style_pad_column(n->obj, ui->line, 0);
        break;
    case CART_UI_PROGRESS:
        n->obj = box(at, n->id);
        lv_obj_set_size(n->obj, LV_PCT(100), ui->font[FONT_BODY].lv.line_height / 2);
        lv_obj_set_style_border_width(n->obj, ui->line, 0);
        lv_obj_set_style_border_color(n->obj, BLACK, 0);
        n->extra = box(n->obj, n->id);
        lv_obj_set_size(n->extra, 0, LV_PCT(100));
        fill(n->extra, BLACK);
        break;
    case CART_UI_TEXT_INPUT:
        n->obj = box(at, n->id);
        lv_obj_set_size(n->obj, LV_PCT(100), 1);
        lv_obj_add_flag(n->obj, LV_OBJ_FLAG_CLICKABLE);
        n->input = uil_input_create(n->obj, &(uil_input_look_t){
            &ui->font[FONT_TITLE].lv, &ui->font[FONT_BODY].lv, ui->row_h, ui->line, ui->radius});
        break;
    case CART_UI_VISUAL:
        n->obj = box(at, n->id);
        lv_obj_set_size(n->obj, LV_PCT(100), 1);
        if (!ui->visual) break;
        fill(n->obj, BLACK);
        lv_obj_add_event_cb(n->obj, draw_visual, LV_EVENT_DRAW_MAIN, ui);
        break;
    case CART_UI_LIST_VIEW:
        n->obj = flex(at, n->id, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_size(n->obj, LV_PCT(100), 1);
        lv_obj_add_flag(n->obj, LV_OBJ_FLAG_CLICKABLE);
        n->body = box(n->obj, n->id);
        lv_obj_set_size(n->body, LV_PCT(100), 1);
        lv_obj_set_flex_grow(n->body, 1);
        n->extra = label(ui, n->obj, FONT_CAPTION);
        lv_obj_set_height(n->extra, ui->footer_h);
        lv_obj_set_style_text_align(n->extra, LV_TEXT_ALIGN_CENTER, 0);
        break;
    default:
        break;
    }
    if (!n->body) n->body = n->obj;
    if (grows(n->kind)) lv_obj_set_flex_grow(n->obj, 1);
}

/* Puts the widget where the tree says. Sheets float and do not count. */
static void place(const cart_ui_lvgl_t *ui, const node_t *n)
{
    const uint32_t p = find(&ui->tree, n->parent);
    if (p == NO_NODE || is_sheet(n->kind)) return;
    const node_t *parent = &ui->tree.node[p];
    int32_t at = is_sheet(parent->kind) || parent->kind == CART_UI_TOP_BAR ? 1 : 0; /* title */
    for (const node_t *s = ui->tree.node; s != n; ++s) {
        if (s->parent == n->parent && !is_sheet(s->kind)) ++at;
    }
    if (lv_obj_get_parent(n->obj) != parent->body) lv_obj_set_parent(n->obj, parent->body);
    lv_obj_move_to_index(n->obj, at);
}

static void set_text(const node_t *n, lv_obj_t *l, const cart_ui_cmd_t *c)
{
    const char *now = lv_label_get_text(l);
    if (c->text_len != 0u && strlen(now) == c->text_len && memcmp(now, c->text, c->text_len) == 0) return;
    char text[CART_UI_TEXT_MAX + 1u - 768u]; /* most are short; the rest goes in place */
    if (c->text_len < sizeof(text)) {
        memcpy(text, c->text, c->text_len);
        text[c->text_len] = '\0';
        lv_label_set_text(l, text);
    } else {
        char *big = (char *)lv_malloc((size_t)c->text_len + 1u);
        LV_ASSERT_MALLOC(big);
        memcpy(big, c->text, c->text_len);
        big[c->text_len] = '\0';
        lv_label_set_text(l, big);
        lv_free(big);
    }
    if (n->kind != CART_UI_TEXT && n->kind != CART_UI_TOP_BAR && (l != n->label || n->kind == CART_UI_PILL_GROUP ||
                                                                 is_sheet(n->kind))) {
        set_hidden(l, c->text_len == 0u);
    }
}

static void set_pills(const cart_ui_lvgl_t *ui, node_t *n, const cart_ui_cmd_t *c)
{
    lv_obj_clean(n->extra);
    const char *from = (const char *)c->text;
    size_t left = c->text_len;
    const int32_t high = ui->compact ? 0 : (ui->row_h - ui->font[FONT_BODY].lv.line_height + 1) / 2 - ui->line;
    for (uint32_t i = 0u; i < n->pills; ++i) {
        const char *nl = (const char *)memchr(from, '\n', left);
        const size_t len = nl ? (size_t)(nl - from) : left;
        cart_ui_cmd_t part = {.text = (const uint8_t *)from, .text_len = (uint16_t)len};
        lv_obj_t *pill = label(ui, n->extra, FONT_BODY);
        lv_label_set_long_mode(pill, LV_LABEL_LONG_MODE_CLIP);
        lv_obj_set_user_data(pill, (void *)(uintptr_t)n->id);
        lv_obj_add_flag(pill, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_width(pill, 1);
        lv_obj_set_flex_grow(pill, 1);
        lv_obj_set_style_pad_ver(pill, LV_MAX(ui->pad / 2, high), 0);
        lv_obj_set_style_text_align(pill, LV_TEXT_ALIGN_CENTER, 0);
        frame(ui, pill);
        set_text(n, pill, &part);
        set_hidden(pill, false);
        from += len + (nl ? 1u : 0u);
        left -= len + (nl ? 1u : 0u);
    }
    show_pills(n);
}

static void set_align(const node_t *n, uint32_t value)
{
    static const lv_flex_align_t f[] = {LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END};
    static const lv_text_align_t t[] = {LV_TEXT_ALIGN_LEFT, LV_TEXT_ALIGN_CENTER, LV_TEXT_ALIGN_RIGHT};
    if (n->kind == CART_UI_TEXT) lv_obj_set_style_text_align(n->obj, t[value], 0);
    else if (n->kind == CART_UI_ROW || n->kind == CART_UI_TOP_BAR) {
        lv_obj_set_flex_align(n->body, f[value], LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    } else if (n->kind != CART_UI_LIST_VIEW) {
        lv_obj_set_flex_align(n->body, LV_FLEX_ALIGN_START, f[value], LV_FLEX_ALIGN_START);
    }
}

static void set_surface(node_t *n, const cart_surface_desc_t *s)
{
    if (s && s->retain) s->retain(s);
    uil_image_set(n->image, s);
    if (n->surface && n->surface->release) n->surface->release(n->surface);
    n->surface = s;
    if (n->kind == CART_UI_IMAGE) lv_obj_set_size(n->obj, s ? s->width : 1, s ? s->height : 1);
    lv_obj_invalidate(n->obj);
}

/* Without an icon the first letter of the name stands there. */
static void show_letter(const node_t *n)
{
    const char *name = lv_label_get_text(n->label);
    char first[5] = {0};
    for (size_t i = 0u; i < 4u && name[i] != '\0' && (i == 0u || ((uint8_t)name[i] & 0xC0u) == 0x80u); ++i) {
        first[i] = name[i];
    }
    lv_label_set_text(n->letter, n->image->icon.pixels ? "" : first);
}

static void set_icon(const cart_ui_lvgl_t *ui, const node_t *n, const cart_ui_cmd_t *c)
{
    char id[CART_APP_ID_MAX];
    cart_icon_t icon = {0};
    bool found = false;
    if (c->text_len != 0u && c->text_len < sizeof(id) && ui->cfg.icons.find) {
        memcpy(id, c->text, c->text_len);
        id[c->text_len] = '\0';
        found = ui->cfg.icons.find(ui->cfg.icons.ctx, id, &icon) && icon.pixels &&
                (icon.side == CART_ICON_SIDE || icon.side == CART_ICON_SIDE / 2u);
    }
    const bool lit = n->image->reversed;
    uil_image_set_icon(n->image, found ? &icon : NULL, (uint32_t)ui->glyph);
    n->image->reversed = lit;
    show_letter(n);
    lv_obj_invalidate(n->extra);
}

/* ---- Commands. live = false tries them on a copy, which holds no widget. ---- */

static cart_err_t parent_of(const tree_t *t, uint32_t parent)
{
    const uint32_t i = find(t, parent);
    if (i == NO_NODE) return CART_ERR_NOT_FOUND;
    return cart_ui_is_container(t->node[i].kind) ? CART_OK : CART_ERR_INVALID;
}

static cart_err_t create(cart_ui_lvgl_t *ui, tree_t *t, const cart_ui_cmd_t *c, bool live)
{
    if (find(t, c->node_id) != NO_NODE) return CART_ERR_INVALID;
    if (c->kind == CART_UI_SCREEN) {
        for (uint32_t i = 0u; i < t->count; ++i) {
            if (t->node[i].kind == CART_UI_SCREEN) return CART_ERR_INVALID;
        }
        memset(t->scene, 0, sizeof(t->scene));
    } else {
        const cart_err_t err = parent_of(t, c->parent_id);
        if (err != CART_OK) return err;
    }
    if (c->kind == CART_UI_TEXT_INPUT && (ui->compact || (ui->cfg.panel.caps & (uint32_t)CART_UI_CAP_TOUCH) == 0u)) {
        return CART_ERR_VERSION; /* nothing to write with */
    }
    if (t->count == CART_UI_LVGL_NODES) return CART_ERR_QUOTA;
    node_t *n = &t->node[t->count++];
    *n = (node_t){
        .id = c->node_id, .parent = c->parent_id, .kind = (uint8_t)c->kind, .visible = true, .enabled = true
    };
    const uint32_t p = find(t, n->parent);
    n->in_bar = c->kind == CART_UI_ROW_BTN && p != NO_NODE && t->node[p].kind == CART_UI_KEY_BAR;
    n->tile = c->kind == CART_UI_ROW_BTN && p != NO_NODE && t->node[p].tiles;
    t->estimate += node_cost(n);
    if (live) {
        build(ui, n, p != NO_NODE ? &t->node[p] : NULL);
    }
    return CART_OK;
}

static uint16_t count_pills(const cart_ui_cmd_t *c)
{
    if (c->text_len == 0u) return 0u;
    uint16_t n = 1u;
    for (uint32_t i = 0u; i < c->text_len; ++i) n = (uint16_t)(n + (c->text[i] == '\n' ? 1u : 0u));
    return n;
}

static void show_value(const cart_ui_lvgl_t *ui, node_t *n, const cart_ui_cmd_t *c)
{
    static const uint8_t style_font[] = {FONT_BODY, FONT_TITLE, FONT_CAPTION};
    switch (c->prop) {
    case CART_UI_PROP_TEXT:
        if (input_of(n)) {
            uil_input_set(n->input, c->text, c->text_len);
            break;
        }
        set_text(n, n->label, c);
        if (n->tile) show_letter(n);
        break;
    case CART_UI_PROP_ICON:
        if (n->tile) set_icon(ui, n, c);
        break;
    case CART_UI_PROP_DETAIL:
        if (n->detail) set_text(n, n->detail, c);
        break;
    case CART_UI_PROP_OPTIONS: set_pills(ui, n, c); break;
    case CART_UI_PROP_VALUE:
        if (n->kind == CART_UI_SWITCH_ROW) show_switch(ui, n);
        else if (n->kind == CART_UI_PILL_GROUP) show_pills(n);
        else if (n->kind == CART_UI_PROGRESS) lv_obj_set_width(n->extra, LV_PCT((int32_t)n->value));
        break;
    case CART_UI_PROP_FONT_PX: {
        if (n->own && n->own->px == c->value) break;
        uil_font_t *other = (uil_font_t *)lv_malloc(sizeof(*other));
        LV_ASSERT_MALLOC(other);
        uil_font_init(other, ui->cfg.font, (uint16_t)c->value, ui->cfg.fallback);
        lv_obj_set_style_text_font(n->obj, &other->lv, 0);
        lv_free(n->own);
        n->own = other;
        break;
    }
    case CART_UI_PROP_GAP:     lv_obj_set_style_pad_gap(n->body, (int32_t)c->value, 0); break;
    case CART_UI_PROP_PADDING: lv_obj_set_style_pad_all(n->body, (int32_t)c->value, 0); break;
    case CART_UI_PROP_WEIGHT:
        if (!is_sheet(n->kind)) {
            lv_obj_set_flex_grow(n->obj, (uint8_t)(c->value == 0u && grows(n->kind) ? 1u : c->value));
        }
        break;
    case CART_UI_PROP_ALIGN:   set_align(n, c->value); break;
    case CART_UI_PROP_STYLE:
        if (input_of(n)) {
            uil_input_plain(n->input, c->value != 0u);
            break;
        }
        if (is_sheet(n->kind)) {
            set_panel(ui, n);
            break;
        }
        if (n->kind == CART_UI_LIST_VIEW) {
            if (c->value == 0u) break;
            lv_obj_set_height(n->extra, ui->compact ? 8 : ui->footer_h);
            lv_obj_set_user_data(n->extra, (void *)(uintptr_t)n->id);
            lv_obj_add_event_cb(n->extra, draw_dots, LV_EVENT_DRAW_MAIN, (void *)(uintptr_t)ui);
            break;
        }
        if (!n->own) lv_obj_set_style_text_font(n->obj, &ui->font[style_font[c->value]].lv, 0);
        break;
    default:                   break; /* settle() takes care of it */
    }
}

static cart_err_t set_prop(cart_ui_lvgl_t *ui, tree_t *t, const cart_ui_cmd_t *c, bool live)
{
    const uint32_t i = find(t, c->node_id);
    if (i == NO_NODE) return CART_ERR_NOT_FOUND;
    node_t *n = &t->node[i];
    if (!cart_ui_prop_allowed(n->kind, c->prop)) return CART_ERR_INVALID;
    if (!cart_ui_prop_is_text(c->prop)) {
        const uint32_t p = find(t, n->parent);
        const uint32_t parent_kind = p != NO_NODE ? t->node[p].kind : 0u;
        if (!cart_ui_node_value_ok(n->kind, parent_kind, c->prop, c->value)) return CART_ERR_INVALID;
    }
    if (c->prop == CART_UI_PROP_STYLE && n->kind == CART_UI_LIST_VIEW) {
        for (uint32_t k = 0u; k < t->count; ++k) {
            if (t->node[k].parent == n->id) return CART_ERR_INVALID; /* rows are made for the one or the other */
        }
        if (n->tiles && c->value == 0u) return CART_ERR_INVALID;
        if (n->tiles) return CART_OK;
        n->tiles = c->value != 0u;
    }
    t->estimate -= node_cost(n);
    switch (c->prop) {
    case CART_UI_PROP_TEXT:
    case CART_UI_PROP_DETAIL:     n->text_len[c->prop - CART_UI_PROP_TEXT] = c->text_len; break;
    case CART_UI_PROP_OPTIONS:    n->text_len[2] = c->text_len; n->pills = count_pills(c); break;
    case CART_UI_PROP_FULL_SCREEN:
        if (!ui->bar) return CART_ERR_INVALID;
        /* fall through */
    case CART_UI_PROP_VALUE:      n->value = (uint8_t)c->value; break;
    case CART_UI_PROP_SCENE:
        if (c->text_len >= sizeof(t->scene)) return CART_ERR_INVALID;
        memset(t->scene, 0, sizeof(t->scene));
        if (c->text_len != 0u) memcpy(t->scene, c->text, c->text_len);
        break;
    case CART_UI_PROP_CLEAR_EVERY: n->clear_every = (uint8_t)c->value; break;
    case CART_UI_PROP_ITEM_COUNT: n->item_count = c->value; break;
    case CART_UI_PROP_PAGE_SIZE:  n->page_size = (uint8_t)c->value; break;
    case CART_UI_PROP_ITEM_INDEX:
        if (n->kind == CART_UI_LIST_VIEW) {
            n->first = n->last_item = c->value;
            n->rows = 0u; /* settle() finds its page */
        } else {
            n->item_index = c->value;
            n->has_index = true;
        }
        break;
    case CART_UI_PROP_VISIBLE:    n->visible = c->value != 0u; break;
    case CART_UI_PROP_ENABLED:    n->enabled = c->value != 0u; break;
    case CART_UI_PROP_WEIGHT:     n->weight = (uint8_t)c->value; break;
    case CART_UI_PROP_KEY:        n->key = (uint8_t)c->value; break;
    case CART_UI_PROP_TOUCH:      n->touch = (uint8_t)c->value; break;
    case CART_UI_PROP_STYLE:
        if (is_sheet(n->kind)) n->panel = (uint8_t)c->value;
        break;
    default:                      break;
    }
    t->estimate += node_cost(n);
    if (c->prop == CART_UI_PROP_BLOB && c->value != CART_HANDLE_INVALID) {
        return cart_handle_get(ui->host, c->value, CART_TYPE_BLOB) ? CART_ERR_VERSION : CART_ERR_NOT_FOUND;
    }
    if (c->prop == CART_UI_PROP_SURFACE) {
        const cart_surface_desc_t *s = NULL;
        if (c->value != CART_HANDLE_INVALID) {
            s = (const cart_surface_desc_t *)cart_handle_get(ui->host, c->value, CART_TYPE_SURFACE);
            if (!s) return CART_ERR_NOT_FOUND;
            if (!cart_surface_valid(s)) return CART_ERR_INVALID;
        }
        if (live) set_surface(n, s);
    }
    if (live) show_value(ui, n, c);
    return CART_OK;
}

static void take_out(tree_t *t, uint32_t i)
{
    --t->count;
    memmove(&t->node[i], &t->node[i + 1u], (t->count - i) * sizeof(t->node[0]));
}

static void delete_node(tree_t *t, uint32_t i, bool live)
{
    node_t *n = &t->node[i];
    t->estimate -= node_cost(n);
    if (live) {
        if (n->image && !input_of(n) && n->kind != CART_UI_TEXT) set_surface(n, NULL);
        lv_obj_delete(n->obj);
        lv_free(n->image); /* or the input, or the font */
    }
    take_out(t, i);
}

/* Children first, so no widget disappears under a node that still names it. */
static cart_err_t remove_subtree(tree_t *t, uint32_t id, bool live)
{
    if (find(t, id) == NO_NODE) return CART_ERR_NOT_FOUND;
    for (;;) {
        uint32_t at = id;
        for (bool deeper = true; deeper;) {
            deeper = false;
            for (uint32_t i = 0u; i < t->count && !deeper; ++i) {
                if (t->node[i].parent == at) {
                    at = t->node[i].id;
                    deeper = true;
                }
            }
        }
        delete_node(t, find(t, at), live);
        if (at == id) return CART_OK;
    }
}

static cart_err_t move(cart_ui_lvgl_t *ui, tree_t *t, const cart_ui_cmd_t *c, bool live)
{
    const uint32_t from = find(t, c->node_id);
    if (from == NO_NODE) return CART_ERR_NOT_FOUND;
    const cart_err_t err = parent_of(t, c->parent_id);
    if (err != CART_OK) return err;
    if (t->node[from].kind == CART_UI_SCREEN || is_inside(t, c->parent_id, c->node_id)) return CART_ERR_INVALID;
    node_t moved = t->node[from];
    const uint32_t old_parent = moved.parent;
    moved.parent = c->parent_id;
    if (old_parent != moved.parent) moved.has_index = false;
    take_out(t, from);

    uint32_t to = 0u;
    for (uint32_t nth = 0u; to < t->count; ++to) {
        if (t->node[to].parent == c->parent_id && nth++ == c->index) break;
    }
    memmove(&t->node[to + 1u], &t->node[to], (t->count - to) * sizeof(t->node[0]));
    t->node[to] = moved;
    ++t->count;
    if (live) {
        place(ui, &t->node[to]);
        if (old_parent != moved.parent && !is_sheet(moved.kind)) lv_obj_set_pos(moved.obj, 0, 0);
    }
    return CART_OK;
}

static cart_err_t run(cart_ui_lvgl_t *ui, tree_t *t, const uint8_t *req, size_t req_len, bool live,
                      cart_refresh_hint_t *out_hint)
{
    cart_rd_t r = cart_rd_init(req, req_len);
    cart_ui_cmd_t c = {.op = CART_UI_COMMIT};
    while (r.pos < r.len && cart_ui_cmd_next(&r, &c)) {
        cart_err_t err = CART_OK;
        switch (c.op) {
        case CART_UI_CREATE:   err = create(ui, t, &c, live); break;
        case CART_UI_SET_PROP: err = set_prop(ui, t, &c, live); break;
        case CART_UI_REMOVE:   err = remove_subtree(t, c.node_id, live); break;
        case CART_UI_MOVE:     err = move(ui, t, &c, live); break;
        case CART_UI_COMMIT:   break;
        }
        if (err != CART_OK) return err;
        if (t->estimate > ui->cfg.app_bytes) return CART_ERR_QUOTA;
    }
    *out_hint = (cart_refresh_hint_t)c.value; /* the last record is COMMIT */
    return CART_OK;
}

/* ---- After every change: what depends on several nodes or on the layout ---- */

static uint32_t item_of(const tree_t *t, const node_t *row)
{
    if (row->has_index) return row->item_index;
    uint32_t nth = 0u;
    for (const node_t *s = t->node; s != row; ++s) {
        if (s->parent == row->parent && !is_sheet(s->kind)) ++nth;
    }
    return nth;
}

static uint32_t items_in(const tree_t *t, const node_t *list)
{
    if (list->item_count != 0u) return list->item_count;
    uint32_t n = 0u; /* a fixed list simply pages through its children */
    for (uint32_t i = 0u; i < t->count; ++i) {
        if (t->node[i].parent == list->id && !is_sheet(t->node[i].kind)) ++n;
    }
    return n;
}

/* How many tiles there is room for, and where each one goes. */
static uint32_t count_tiles(const cart_ui_lvgl_t *ui, node_t *list)
{
    const int32_t width = lv_obj_get_width(list->body), height = lv_obj_get_height(list->body);
    const int32_t gap = ui->compact ? ui->pad / 2 : ui->pad * 2;
    const int32_t each = ui->tile + ui->pad / 2 + ui->font[FONT_NAME].lv.line_height + gap;
    const int32_t cols = LV_MAX(width / (ui->tile * 5 / 4), 1), lines = LV_MAX(height / each, 1);
    list->cols = (uint32_t)cols;
    return (uint32_t)(cols * lines);
}

static void place_tile(const cart_ui_lvgl_t *ui, const node_t *list, const node_t *n, uint32_t nth, uint32_t total)
{
    const int32_t cols = (int32_t)list->cols, lines = LV_MAX((int32_t)list->rows / cols, 1);
    const int32_t w = lv_obj_get_width(list->body) / cols, h = lv_obj_get_height(list->body) / lines;
    /* A few on a single line stand in the middle. */
    const int32_t from = lines == 1 && total < list->cols ? (cols - (int32_t)total) * w / 2 : 0;
    const int32_t name = ui->font[FONT_NAME].lv.line_height, gap = ui->pad / 2;
    const int32_t top = LV_MAX((h - ui->tile - gap - name) / 2, 0);
    lv_obj_set_pos(n->obj, from + (int32_t)nth % cols * w, (int32_t)nth / cols * h);
    lv_obj_set_size(n->obj, w, h);
    lv_obj_set_y(n->extra, top);
    lv_obj_set_y(n->label, top + ui->tile + gap);
}

static void settle_list(cart_ui_lvgl_t *ui, node_t *list)
{
    tree_t *t = &ui->tree;
    const int32_t height = lv_obj_get_height(list->body);
    uint32_t rows = list->tiles ? count_tiles(ui, list) : height > ui->row_h ? (uint32_t)(height / ui->row_h) : 1u;
    if (list->page_size != 0u && rows > list->page_size) rows = list->page_size;
    if (list->tiles && rows > list->cols) rows -= rows % list->cols; /* whole lines */
    const uint32_t total = items_in(t, list);
    if (rows != list->rows) list->first -= list->first % rows; /* keep the top item on the page */
    list->rows = rows;
    if (list->first >= total) list->first = total != 0u ? (total - 1u) / rows * rows : 0u;

    for (uint32_t i = 0u; i < t->count; ++i) {
        const node_t *row = &t->node[i];
        if (row->parent != list->id || is_sheet(row->kind)) continue;
        const uint32_t item = item_of(t, row);
        const bool shown = row->visible && item >= list->first && item - list->first < rows && item < total;
        set_hidden(row->obj, !shown);
        if (!shown) continue;
        if (row->tile) {
            place_tile(ui, list, row, item - list->first, total);
            continue;
        }
        lv_obj_set_pos(row->obj, 0, (int32_t)(item - list->first) * ui->row_h);
        lv_obj_set_size(row->obj, LV_PCT(100), ui->row_h);
    }
    if (list->tiles) {
        lv_obj_invalidate(list->extra);
    } else if (total > rows && !ui->compact) {
        lv_label_set_text_fmt(list->extra, "%" LV_PRIu32 " / %" LV_PRIu32, list->first / rows + 1u,
                              (total - 1u) / rows + 1u);
    } else {
        lv_label_set_text_static(list->extra, "");
    }

    if (list->item_count == 0u) return;
    uint32_t want = total - list->first;
    if (want > rows) want = rows;
    if (list->asked_first != list->first || list->asked_rows != want || list->asked_count != total) {
        list->asked_first = list->first;
        list->asked_rows = want;
        list->asked_count = total;
        list->ask = true;
    }
}

static bool fills(const tree_t *t, uint32_t sheet)
{
    for (uint32_t i = 0u; i < t->count; ++i) {
        const node_t *n = &t->node[i];
        if (n->parent == sheet && n->visible && (n->weight != 0u || grows(n->kind))) {
            return true;
        }
    }
    return false;
}

/* ---- Focus ---- */

/* The last visible sheet is in front; 0 = the screen. */
static uint32_t front_sheet(const tree_t *t)
{
    const node_t *front = NULL;
    for (uint32_t i = 0u; i < t->count; ++i) {
        const node_t *n = &t->node[i];
        if (is_cover(n) && all_up(t, n, false) &&
            (!front || lv_obj_get_index(n->obj) > lv_obj_get_index(front->obj))) {
            front = n;
        }
    }
    return front ? front->id : 0u;
}

static bool in_layer(const tree_t *t, const node_t *n, uint32_t layer)
{
    if (layer != 0u) return is_inside(t, n->id, layer);
    for (uint32_t i = find(t, n->id); i != NO_NODE; i = find(t, t->node[i].parent)) {
        if (is_sheet(t->node[i].kind)) return false;
    }
    return true;
}

/* NULL unless it lies in a list. */
static node_t *list_of(tree_t *t, const node_t *n)
{
    const uint32_t p = find(t, n->parent);
    return p != NO_NODE && t->node[p].kind == CART_UI_LIST_VIEW ? &t->node[p] : NULL;
}

/* Rows of a list can be stepped on even when they cannot be pressed, else there
 * would be no way past them. */
static bool can_focus(cart_ui_lvgl_t *ui, const node_t *n)
{
    return is_control(n->kind) && !n->in_bar && all_up(&ui->tree, n, false) && !lv_obj_has_flag(n->obj, LV_OBJ_FLAG_HIDDEN) &&
           in_layer(&ui->tree, n, ui->focus.layer) && (all_up(&ui->tree, n, true) || list_of(&ui->tree, n));
}

static void focus_on(cart_ui_lvgl_t *ui, const node_t *n)
{
    const node_t *list = list_of(&ui->tree, n);
    ui->focus.node = n->id;
    ui->focus.list = list ? list->id : 0u;
    ui->focus.item = list ? item_of(&ui->tree, n) : 0u;
}

/* The row that shows the item now, 0 while the application has not sent it. */
static uint32_t row_of(const tree_t *t, uint32_t list, uint32_t item)
{
    for (uint32_t i = 0u; i < t->count; ++i) {
        const node_t *n = &t->node[i];
        if (n->parent == list && is_control(n->kind) && !lv_obj_has_flag(n->obj, LV_OBJ_FLAG_HIDDEN) &&
            item_of(t, n) == item) {
            return n->id;
        }
    }
    return 0u;
}

/* Still there? A control keeps the focus while it is disabled for a moment. */
static bool focus_holds(cart_ui_lvgl_t *ui)
{
    focus_t *f = &ui->focus;
    const uint32_t i = find(&ui->tree, f->list != 0u ? f->list : f->node);
    if (i == NO_NODE || !f->chosen) return false;
    const node_t *n = &ui->tree.node[i];
    if (!all_up(&ui->tree, n, false) || !in_layer(&ui->tree, n, f->layer)) return false;
    if (f->list == 0u) return true;
    const uint32_t total = items_in(&ui->tree, n);
    if (total == 0u) return false;
    if (f->item >= total) f->item = total - 1u;
    f->node = row_of(&ui->tree, f->list, f->item);
    return true;
}

/* The application gets the keys itself then. */
static bool has_canvas(const cart_ui_lvgl_t *ui)
{
    for (uint32_t i = 0u; i < ui->tree.count; ++i) {
        const node_t *n = &ui->tree.node[i];
        if (n->kind == CART_UI_CANVAS && all_up(&ui->tree, n, false) && in_layer(&ui->tree, n, ui->focus.layer)) {
            return true;
        }
    }
    return false;
}

/* The first item of a list, else the first control from the top. */
static void focus_first(cart_ui_lvgl_t *ui)
{
    tree_t *t = &ui->tree;
    const node_t *best = NULL;
    int64_t best_at = 0;
    ui->focus = (focus_t){.layer = ui->focus.layer};
    if (has_canvas(ui)) return;
    for (uint32_t i = 0u; i < t->count; ++i) {
        const node_t *n = &t->node[i];
        if (n->kind == CART_UI_LIST_VIEW && items_in(t, n) != 0u && all_up(t, n, true) && all_up(t, n, false) &&
            in_layer(t, n, ui->focus.layer)) {
            ui->focus.list = n->id;
            /* Where it was before another page was in front. */
            ui->focus.item = n->last_item >= n->first && n->last_item - n->first < n->rows &&
                             n->last_item < items_in(t, n) ? n->last_item : n->first;
            ui->focus.node = row_of(t, n->id, ui->focus.item);
            return;
        }
        if (!can_focus(ui, n)) continue;
        lv_area_t a;
        lv_obj_get_coords(n->obj, &a);
        const int64_t at = (int64_t)a.y1 * 65536 + a.x1;
        if (best && at >= best_at) continue;
        best = n;
        best_at = at;
    }
    if (best) focus_on(ui, best);
}

static void settle_focus(cart_ui_lvgl_t *ui)
{
    const uint32_t layer = front_sheet(&ui->tree);
    if (layer != ui->focus.layer) {
        if (ui->focus.layer == 0u) ui->below = ui->focus;
        ui->focus = layer == 0u ? ui->below : (focus_t){.layer = layer};
    }
    if (!focus_holds(ui)) focus_first(ui);
    const uint32_t list = ui->focus.list != 0u ? find(&ui->tree, ui->focus.list) : NO_NODE;
    if (list != NO_NODE) ui->tree.node[list].last_item = ui->focus.item;
    for (uint32_t i = 0u; i < ui->tree.count; ++i) paint(ui, &ui->tree.node[i]);
}

/* ---- Status bar and full screen ---- */

static const node_t *screen_of(const tree_t *t)
{
    uint32_t i = 0u;
    while (i < t->count && t->node[i].kind != CART_UI_SCREEN) ++i;
    return i < t->count ? &t->node[i] : NULL;
}

/* What the person chose counts where the application leaves a choice. */
static bool is_full(cart_ui_lvgl_t *ui)
{
    const node_t *screen = screen_of(&ui->tree);
    if (!ui->bar) return true;
    if (!screen || screen->value == CART_UI_FULL_NEVER) return false;
    if (ui->choice == CHOICE_UNREAD) {
        const cart_ui_lvgl_full_t *keep = &ui->cfg.full;
        const char *id = cart_host_app_id(ui->host);
        bool on = false;
        const bool kept = keep->load && id && keep->load(keep->ctx, id, &on);
        ui->choice = !kept ? CHOICE_NONE : on ? CHOICE_FULL : CHOICE_BAR;
    }
    return ui->choice == CHOICE_NONE ? screen->value == CART_UI_FULL_FIRST : ui->choice == CHOICE_FULL;
}

static int32_t room(cart_ui_lvgl_t *ui) { return ui->cfg.panel.height - (is_full(ui) ? 0 : ui->bar_h); }

static void fit_screen(cart_ui_lvgl_t *ui)
{
    const node_t *screen = screen_of(&ui->tree);
    if (!ui->bar || !screen) return;
    const int32_t high = room(ui);
    if (lv_obj_get_style_height(screen->obj, LV_PART_MAIN) != high) {
        lv_obj_set_height(screen->obj, high);
        lv_obj_set_y(screen->obj, ui->cfg.panel.height - high);
    }
    ui->resized = ui->resized || (ui->room != 0 && ui->room != high);
    ui->room = high;
}

static void settle(cart_ui_lvgl_t *ui)
{
    tree_t *t = &ui->tree;
    fit_screen(ui);
    for (uint32_t i = 0u; i < t->count; ++i) {
        const node_t *n = &t->node[i];
        set_hidden(n->obj, is_sheet(n->kind) ? !all_up(t, n, false) : !n->visible);
        paint(ui, n);
        if (n->in_bar) { /* nothing on it, nothing there */
            lv_obj_set_style_bg_opa(n->obj, n->text_len[0] != 0u ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
            if (!ui->compact || ui->cfg.two_tone) {
                lv_obj_set_style_border_opa(n->obj, n->text_len[0] != 0u ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
            }
            if (n->extra) set_hidden(n->extra, n->text_len[0] == 0u);
        }
        /* A panel with something that fills it needs a height of its own. */
        if (is_sheet(n->kind)) lv_obj_set_height(n->body, n->panel == 0u && fills(t, n->id) ? LV_PCT(75) : LV_SIZE_CONTENT);
        if (n->panel == 2u) lv_obj_set_y(n->obj, ui->cfg.panel.height - room(ui));
    }
    lv_obj_t *root = lv_display_get_screen_active(ui->display);
    lv_obj_update_layout(root);
    for (uint32_t i = 0u; i < t->count; ++i) {
        if (t->node[i].kind == CART_UI_LIST_VIEW) settle_list(ui, &t->node[i]);
    }
    if (ui->keys) settle_focus(ui);
    lv_obj_update_layout(root);
    ui->dirty = true;
}

/* ---- Events to the application ---- */

/* Where the finger is, in the canvas it came down on. */
static void tell(cart_ui_lvgl_t *ui, const node_t *n, cart_ui_touch_t what)
{
    lv_area_t at;
    lv_obj_get_coords(n->obj, &at);
    const cart_ui_event_t e = {
        .kind = CART_UI_EV_TOUCH, .node_id = n->id, .value = (int32_t)what,
        .x = (int16_t)(ui->touch.x - at.x1), .y = (int16_t)(ui->touch.y - at.y1)
    };
    const cart_event_t ev = cart_ui_event_encode(&e, ui->svc_id, cart_host_app_gen(ui->host));
    (void)cart_post_event(ui->host, &ev);
}

static bool post(cart_ui_lvgl_t *ui, cart_ui_event_kind_t kind, uint32_t node, int32_t value,
                 uint32_t start, uint32_t count)
{
    const cart_ui_event_t e = {.kind = kind, .node_id = node, .value = value, .start = start, .count = count};
    const cart_event_t ev = cart_ui_event_encode(&e, ui->svc_id, cart_host_app_gen(ui->host));
    return cart_post_event(ui->host, &ev) == CART_OK;
}

static void send_requests(cart_ui_lvgl_t *ui)
{
    const node_t *screen = ui->resized ? screen_of(&ui->tree) : NULL;
    if (screen) ui->resized = !post(ui, CART_UI_EV_RESIZED, screen->id, 0, 0u, 0u);
    for (uint32_t i = 0u; i < ui->tree.count; ++i) {
        node_t *n = &ui->tree.node[i];
        if (n->kind == CART_UI_LIST_VIEW && n->ask) {
            n->ask = !post(ui, CART_UI_EV_LIST_REQUEST_RANGE, n->id, 0, n->asked_first, n->asked_rows);
            if (!n->ask) ui->items_by = ui->cfg.sys.now_us(ui->cfg.sys.ctx) + ITEMS_MS * 1000u;
        }
    }
}

/* ---- Service ---- */

static cart_err_t apply(cart_ui_lvgl_t *ui, cart_mem_account_t account, const uint8_t *req, size_t req_len)
{
    cart_err_t err = cart_ui_batch_check(req, req_len);
    if (err != CART_OK) return err;
    ui->trial = ui->tree;
    cart_refresh_hint_t hint = CART_REFRESH_AUTO;
    err = run(ui, &ui->trial, req, req_len, false, &hint);
    if (err != CART_OK) return err;
    if (ui->ticket == 0u) {
        cart_mem_ledger_t *ledger = cart_host_memory(ui->host);
        err = cart_mem_reserve(ledger, account, ui->cfg.app_bytes, &ui->ticket);
        if (err != CART_OK) return err;
        (void)cart_mem_commit(ledger, ui->ticket, ui->cfg.app_bytes);
    }

    /* Every check has passed on the same tree, so this cannot stop half way. */
    const bool was = uil_mem_for_app(true);
    err = run(ui, &ui->tree, req, req_len, true, &hint);
    LV_ASSERT(err == CART_OK);
    settle(ui);
    (void)uil_mem_for_app(was);
    if (hint > ui->hint) ui->hint = hint;
    ui->items_by = 0u;
    send_requests(ui);
    cart_host_mark_ui_dirty(ui->host);
    return CART_OK;
}

static cart_err_t node_size(const cart_ui_lvgl_t *ui, uint32_t id, cart_wr_t *w)
{
    const uint32_t i = find(&ui->tree, id);
    if (i == NO_NODE) return CART_ERR_NOT_FOUND;
    const int32_t width = lv_obj_get_width(ui->tree.node[i].obj);
    const int32_t height = lv_obj_get_height(ui->tree.node[i].obj);
    if (width <= 0 || height <= 0) return CART_ERR_INVALID; /* never laid out */
    cart_ui_size_encode(w, (uint16_t)width, (uint16_t)height);
    return CART_OK;
}

static cart_err_t text_of(cart_ui_lvgl_t *ui, uint32_t id, cart_wr_t *w)
{
    const uint32_t i = find(&ui->tree, id);
    if (i == NO_NODE) return CART_ERR_NOT_FOUND;
    if (!input_of(&ui->tree.node[i])) return CART_ERR_INVALID;
    size_t len = 0u;
    const bool was = uil_mem_for_app(true);
    const char *text = uil_input_get(ui->tree.node[i].input, &len);
    (void)uil_mem_for_app(was);
    ui->dirty = true;
    cart_wr_bytes(w, text, len);
    return CART_OK;
}

/* The person's choice, for this application from now on. */
static void choose_full(cart_ui_lvgl_t *ui, bool on)
{
    const cart_ui_lvgl_full_t *keep = &ui->cfg.full;
    const char *id = cart_host_app_id(ui->host);
    (void)is_full(ui); /* has read what was kept */
    const bool same = ui->choice == (on ? CHOICE_FULL : CHOICE_BAR);
    ui->choice = on ? CHOICE_FULL : CHOICE_BAR;
    if (same) return;
    if (keep->save && id) keep->save(keep->ctx, id, on);
    const bool was = uil_mem_for_app(true);
    settle(ui);
    (void)uil_mem_for_app(was);
    send_requests(ui);
    cart_host_mark_ui_dirty(ui->host);
}

static cart_err_t ui_call(void *ctx, cart_host_t *host, cart_mem_account_t account, uint16_t op,
                          const uint8_t *req, size_t req_len, uint8_t *resp, size_t *resp_io_len)
{
    cart_ui_lvgl_t *ui = (cart_ui_lvgl_t *)ctx;
    ui->host = host;
    ui->svc_id = account.svc_id;
    if (op == CART_UI_OP_SURFACE) {
        return ui_upload_surface(&ui->cfg.sys, host, account, req, req_len, resp, resp_io_len);
    }
    if (op == CART_UI_OP_APPLY_BATCH) {
        if (resp_io_len) *resp_io_len = 0u;
        return apply(ui, account, req, req_len);
    }
    if (!resp || !resp_io_len) return CART_ERR_INVALID;
    cart_wr_t w = cart_wr_init(resp, *resp_io_len);
    if (op == CART_UI_OP_GET_METRICS) {
        if (req_len != 0u) return CART_ERR_INVALID;
        const cart_panel_t *p = &ui->cfg.panel;
        const uint32_t caps = p->caps | (ui->visual ? (uint32_t)CART_UI_CAP_VISUAL : 0u) |
                              (ui->bar ? (uint32_t)CART_UI_CAP_STATUS_BAR : 0u);
        cart_ui_metrics_encode(&w, &(cart_ui_metrics_t){p->width, (uint16_t)room(ui), p->dpi, caps});
    } else if (op == CART_UI_OP_FULL_SCREEN) {
        bool on = false;
        if (!ui->bar || (req_len != 0u && !cart_ui_full_decode(req, req_len, &on))) return CART_ERR_INVALID;
        if (*resp_io_len < CART_UI_FULL_SIZE) return CART_ERR_OVERFLOW;
        if (req_len != 0u) choose_full(ui, on);
        cart_wr_u32(&w, is_full(ui) ? 1u : 0u);
    } else {
        uint32_t id = 0u;
        if ((op != CART_UI_OP_GET_SIZE && op != CART_UI_OP_GET_TEXT) || !cart_ui_size_req_decode(req, req_len, &id)) {
            return CART_ERR_INVALID;
        }
        const cart_err_t err = op == CART_UI_OP_GET_TEXT ? text_of(ui, id, &w) : node_size(ui, id, &w);
        if (err != CART_OK) return err;
    }
    if (w.bad) return CART_ERR_OVERFLOW;
    *resp_io_len = w.len;
    return CART_OK;
}

static void clear(cart_ui_lvgl_t *ui)
{
    ui->focus = ui->below = (focus_t){0};
    while (ui->tree.count != 0u) (void)remove_subtree(&ui->tree, ui->tree.node[0].id, true);
    ui->tree.estimate = 0u;
    ui->items_by = 0u;
    ui->touch.down = false;
    ui->touch.node = 0u;
}

static void ui_unload(void *ctx, cart_host_t *host, uint32_t old_app_gen)
{
    (void)old_app_gen;
    cart_ui_lvgl_t *ui = (cart_ui_lvgl_t *)ctx;
    clear(ui);
    ui->room = 0;
    ui->resized = false;
    ui->choice = CHOICE_UNREAD;
    if (ui->ticket != 0u) (void)cart_mem_release(cart_host_memory(host), ui->ticket);
    ui->ticket = 0u;
}

cart_service_t cart_ui_lvgl_service(cart_ui_lvgl_t *ui)
{
    return (cart_service_t){
        .name = CART_UI_SERVICE, .version = CART_UI_VERSION, .ctx = ui, .call_sync = ui_call,
        .on_app_unload = ui_unload
    };
}

/* ---- Touch ---- */

static node_t *node_at(cart_ui_lvgl_t *ui, int32_t x, int32_t y, uint32_t *out_pill)
{
    lv_point_t p = {x, y};
    lv_obj_t *o = ui->notice ? NULL : lv_indev_search_obj(lv_display_get_screen_active(ui->display), &p);
    const uint32_t id = o ? (uint32_t)(uintptr_t)lv_obj_get_user_data(o) : 0u;
    const uint32_t i = id != 0u ? find(&ui->tree, id) : NO_NODE;
    if (i == NO_NODE) return NULL;
    node_t *n = &ui->tree.node[i];
    *out_pill = NO_NODE;
    if (n->kind == CART_UI_PILL_GROUP) *out_pill = (uint32_t)lv_obj_get_index(o);
    return n;
}

static void press_key(const cart_ui_lvgl_t *ui, const node_t *n, bool on)
{
    lv_obj_set_style_bg_color(n->obj, on ? BLACK : ui->cfg.two_tone ? WHITE : FAINT, 0);
    lv_obj_set_style_text_color(n->label, on ? WHITE : BLACK, 0);
    if (n->extra) lv_obj_set_style_text_color(n->extra, on ? WHITE : DUSK, 0);
}

/* Whatever can be pressed is in reverse under the finger. */
static void mark_pressed(const cart_ui_lvgl_t *ui, const node_t *n, bool on)
{
    const uint32_t part = ui->touch.pill;
    if (!is_control(n->kind)) return;
    if (n->in_bar) {
        press_key(ui, n, on);
    } else if (n->tile) {
        paint_tile(ui, n, on || ui->focus.node == n->id, on || all_up(&ui->tree, n, true));
    } else if (n->kind == CART_UI_PILL_GROUP) {
        lv_obj_t *pill = part < n->pills ? lv_obj_get_child(n->extra, (int32_t)part) : NULL;
        if (!on || !pill) {
            show_pills(n);
            return;
        }
        fill(pill, BLACK);
        lv_obj_set_style_text_color(pill, WHITE, 0);
    } else if (n->kind == CART_UI_STEP_ROW) {
        const bool lit = ui->focus.node == n->id;
        if (part < 2u) paint_step(part == 0u ? n->extra : n->letter, on != lit, lit);
    } else {
        paint_control(ui, n, on || ui->focus.node == n->id);
    }
}

/* The node under the finger since it came down, if the application kept it. */
static node_t *pressed(cart_ui_lvgl_t *ui)
{
    const uint32_t i = ui->touch.node != 0u ? find(&ui->tree, ui->touch.node) : NO_NODE;
    return i != NO_NODE ? &ui->tree.node[i] : NULL;
}

static void unpress(cart_ui_lvgl_t *ui)
{
    const node_t *n = pressed(ui);
    if (!n) return;
    const bool was = uil_mem_for_app(true);
    mark_pressed(ui, n, false);
    (void)uil_mem_for_app(was);
    ui->dirty = true;
}

static bool turn(cart_ui_lvgl_t *ui, node_t *n, int dir)
{
    if (!all_up(&ui->tree, n, true)) return true;
    if (n->kind == CART_UI_CANVAS) {
        (void)post(ui, CART_UI_EV_SWIPE_PAGE, n->id, dir, 0u, 0u);
        return true;
    }
    const uint32_t total = items_in(&ui->tree, n), rows = n->rows != 0u ? n->rows : 1u;
    if (dir > 0 ? n->first + rows >= total : n->first == 0u) return true;
    const uint32_t step = dir > 0 || n->first >= rows ? rows : n->first;
    n->first = dir > 0 ? n->first + step : n->first - step;
    if (ui->focus.list == n->id) { /* the same row of the other page */
        ui->focus.item = dir > 0 ? ui->focus.item + step : ui->focus.item - step;
        if (ui->focus.item >= total) ui->focus.item = total - 1u;
    }
    const bool was = uil_mem_for_app(true);
    settle(ui);
    (void)uil_mem_for_app(was);
    send_requests(ui);
    return true;
}

/* A button that stands for a key does what the key would do. */
static void press_button(cart_ui_lvgl_t *ui, const node_t *n)
{
    const uint32_t key = n->key;
    if (key == 0u) {
        (void)post(ui, CART_UI_EV_CLICK, n->id, 0, 0u, 0u);
    } else if (!cart_ui_lvgl_key(ui, key)) {
        const cart_event_t ev = {.type = CART_EV_KEY, .target_app_gen = cart_host_app_gen(ui->host), .arg0 = key};
        (void)cart_post_event(ui->host, &ev);
    }
}

static void tapped(cart_ui_lvgl_t *ui, node_t *n)
{
    const int32_t x = ui->touch.x0;
    lv_area_t at;
    switch (n->kind) {
    case CART_UI_CANVAS:
    case CART_UI_LIST_VIEW: {
        lv_obj_get_coords(n->obj, &at);
        const int32_t third = lv_area_get_width(&at) / 3;
        if (x < at.x1 + third) (void)turn(ui, n, -1);
        else if (x > at.x2 - third) (void)turn(ui, n, 1);
        else if (n->kind == CART_UI_CANVAS) (void)post(ui, CART_UI_EV_CLICK, n->id, 0, 0u, 0u);
        break;
    }
    case CART_UI_SWITCH_ROW: /* unchanged if the application cannot hear of it */
        if (post(ui, CART_UI_EV_TOGGLE_CHANGED, n->id, n->value == 0u, 0u, 0u)) {
            n->value = n->value == 0u;
            show_switch(ui, n);
        }
        break;
    case CART_UI_PILL_GROUP:
        if (ui->touch.pill < n->pills && ui->touch.pill <= 255u && ui->touch.pill != n->value &&
            post(ui, CART_UI_EV_PILL_SELECTED, n->id, (int32_t)ui->touch.pill, 0u, 0u)) {
            n->value = (uint8_t)ui->touch.pill;
            show_pills(n);
        }
        break;
    case CART_UI_ROW_BTN:
        press_button(ui, n);
        break;
    case CART_UI_BOTTOM_SHEET:
    case CART_UI_MODAL_CARD:
        (void)post(ui, CART_UI_EV_SHEET_DISMISSED, n->id, 0, 0u, 0u);
        break;
    default:
        (void)post(ui, CART_UI_EV_CLICK, n->id, 0, 0u, 0u);
        break;
    }
    ui->dirty = true;
}

static void swiped(cart_ui_lvgl_t *ui, node_t *n, int32_t dx, int32_t dy)
{
    for (;;) { /* a row passes it on to its list */
        if (n->kind == CART_UI_CANVAS || n->kind == CART_UI_LIST_VIEW) break;
        const uint32_t p = find(&ui->tree, n->parent);
        if (p == NO_NODE) return;
        n = &ui->tree.node[p];
    }
    const bool sideways = LV_ABS(dx) >= LV_ABS(dy);
    if (!sideways && n->kind == CART_UI_CANVAS) return;
    (void)turn(ui, n, (sideways ? dx : dy) < 0 ? 1 : -1);
}

/* The button of a step row a finger means: a little beside it, or on its half of
 * the value, will do. */
static uint32_t step_at(const cart_ui_lvgl_t *ui, const node_t *n, int32_t x)
{
    lv_area_t less, more;
    lv_obj_get_coords(n->extra, &less);
    lv_obj_get_coords(n->letter, &more);
    if (x < less.x1 - ui->pad) return NO_NODE;
    return x < (less.x1 + more.x2) / 2 ? 0u : 1u;
}

/* A finger on a canvas that follows it, or on a keyboard. */
static bool followed(cart_ui_lvgl_t *ui, bool down, bool other_place)
{
    node_t *n = pressed(ui);
    if (!n) return false;
    if (input_of(n)) {
        if (down) return true;
        const bool was = uil_mem_for_app(true);
        uil_input_up(n->input, ui->touch.x, ui->touch.y);
        (void)uil_mem_for_app(was);
        ui->dirty = true;
        return true;
    }
    if (!ui->touch.told) return false;
    if (!down) tell(ui, n, CART_UI_TOUCH_UP);
    else if (other_place && ui->touch.moved) tell(ui, n, CART_UI_TOUCH_MOVE);
    return true;
}

void cart_ui_lvgl_pointer(cart_ui_lvgl_t *ui, int32_t x, int32_t y, bool down)
{
    const bool other_place = x != ui->touch.x || y != ui->touch.y;
    ui->touch.x = x;
    ui->touch.y = y;
    if (down && !ui->touch.down) {
        uint32_t pill = NO_NODE;
        node_t *n = node_at(ui, x, y, &pill);
        ui->touch.down = true;
        ui->touch.moved = ui->touch.long_sent = false;
        ui->touch.x0 = x;
        ui->touch.y0 = y;
        ui->touch.pill = n && n->kind == CART_UI_STEP_ROW ? step_at(ui, n, x) : pill;
        ui->touch.since_us = ui->cfg.sys.now_us(ui->cfg.sys.ctx);
        ui->touch.node = n && all_up(&ui->tree, n, true) ? n->id : 0u;
        ui->touch.mode = n ? n->touch : 0u;
        ui->touch.told = ui->touch.node != 0u && ui->touch.mode == 2u;
        if (ui->touch.told) tell(ui, n, CART_UI_TOUCH_DOWN);
        if (ui->touch.node != 0u) {
            const bool was = uil_mem_for_app(true);
            if (input_of(n)) uil_input_down(n->input, x, y);
            mark_pressed(ui, n, true);
            (void)uil_mem_for_app(was);
            ui->dirty = true;
        }
        return;
    }
    if (!ui->touch.down) return;
    const int32_t dx = x - ui->touch.x0, dy = y - ui->touch.y0;
    const int32_t far = LV_MAX(LV_ABS(dx), LV_ABS(dy));
    if (!ui->touch.moved && far > ui->cfg.panel.dpi / 12) {
        ui->touch.moved = true; /* no tap any more */
        unpress(ui);
    }
    const bool taken = followed(ui, down, other_place);
    if (down) return;
    ui->touch.down = false;
    if (taken) {
        ui->touch.node = 0u;
        return;
    }
    unpress(ui);
    node_t *n = pressed(ui);
    ui->touch.node = 0u;
    if (!n || ui->touch.long_sent) return;
    const bool was = uil_mem_for_app(true);
    if (ui->keys && !ui->touch.moved && is_control(n->kind) && !n->in_bar) { /* the keys go on from there */
        focus_on(ui, n);
        ui->focus.chosen = true;
        settle(ui);
    }
    if (!ui->touch.moved && n->kind == CART_UI_STEP_ROW) {
        if (ui->touch.pill < 2u) (void)post(ui, CART_UI_EV_STEP, n->id, ui->touch.pill == 0u ? -1 : 1, 0u, 0u);
    } else if (!ui->touch.moved && ui->touch.mode == 1u) tell(ui, n, CART_UI_TOUCH_TAP);
    else if (!ui->touch.moved) tapped(ui, n);
    else if (is_sheet(n->kind)) tapped(ui, n); /* beside it a finger need not be exact */
    else if (far > ui->cfg.panel.dpi / 5) swiped(ui, n, dx, dy);
    (void)uil_mem_for_app(was);
}

bool cart_ui_lvgl_turn(cart_ui_lvgl_t *ui, int dir)
{
    if (ui->notice) return false;
    const uint32_t front = front_sheet(&ui->tree);
    for (uint32_t i = 0u; i < ui->tree.count; ++i) {
        node_t *n = &ui->tree.node[i];
        if ((n->kind == CART_UI_CANVAS || (n->kind == CART_UI_LIST_VIEW && !ui->keys)) && all_up(&ui->tree, n, false) &&
            (front == 0u || is_inside(&ui->tree, n->id, front))) {
            return turn(ui, n, dir < 0 ? -1 : 1);
        }
    }
    return false;
}

/* ---- Keys ---- */

static bool has_text(lv_obj_t *o, const char *needle, lv_obj_t **out)
{
    if (!o || lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return false;
    for (uint32_t i = lv_obj_get_child_count(o); i-- > 0u;) { /* what is on top first */
        if (has_text(lv_obj_get_child(o, (int32_t)i), needle, out)) return true;
    }
    if (!lv_obj_check_type(o, &lv_label_class) || !strstr(lv_label_get_text(o), needle)) return false;
    *out = o;
    return true;
}

/* The nearest control in a direction, measured between the edges that face each
 * other, then between the middles. */
static const node_t *neighbour(cart_ui_lvgl_t *ui, const node_t *from, uint32_t key)
{
    const bool upright = key == CART_KEY_UP || key == CART_KEY_DOWN;
    const bool ahead = key == CART_KEY_DOWN || key == CART_KEY_RIGHT;
    const node_t *best = NULL;
    int64_t best_far = 0;
    lv_area_t a, b;
    lv_obj_get_coords(from->obj, &a);
    for (uint32_t i = 0u; i < ui->tree.count; ++i) {
        const node_t *n = &ui->tree.node[i];
        if (n == from || !can_focus(ui, n)) continue;
        lv_obj_get_coords(n->obj, &b);
        const int32_t gap = upright ? (ahead ? b.y1 - a.y2 : a.y1 - b.y2) : (ahead ? b.x1 - a.x2 : a.x1 - b.x2);
        if (gap <= 0 || (!upright && (b.y1 > a.y2 || b.y2 < a.y1))) continue;
        const int32_t side = upright ? LV_ABS(a.x1 + a.x2 - b.x1 - b.x2) : LV_ABS(a.y1 + a.y2 - b.y1 - b.y2);
        const int64_t far = (int64_t)gap * 65536 + side;
        if (best && far >= best_far) continue;
        best = n;
        best_far = far;
    }
    return best;
}

/* To the sides by one, on over the end of a line. Down from above an unfinished
 * line goes to its last tile. */
static bool move_in_tiles(cart_ui_lvgl_t *ui, node_t *list, uint32_t key, uint32_t total)
{
    uint32_t *item = &ui->focus.item;
    const uint32_t cols = list->cols != 0u ? list->cols : 1u, line = *item / cols;
    if (key == CART_KEY_LEFT && *item != 0u) --*item;
    else if (key == CART_KEY_RIGHT && *item + 1u < total) ++*item;
    else if (key == CART_KEY_UP && line != 0u) *item -= cols;
    else if (key == CART_KEY_DOWN && line < (total - 1u) / cols) *item = LV_MIN(*item + cols, total - 1u);
    else return false;
    list->first = *item / list->rows * list->rows;
    return true;
}

/* Up and down by one item, to the sides by a page. False at the end. */
static bool move_in_list(cart_ui_lvgl_t *ui, node_t *list, uint32_t key)
{
    const uint32_t total = items_in(&ui->tree, list), rows = list->rows != 0u ? list->rows : 1u;
    uint32_t *item = &ui->focus.item;
    if (list->tiles && list->rows != 0u && total != 0u) return move_in_tiles(ui, list, key, total);
    switch (key) {
    case CART_KEY_UP:
        if (*item == 0u) return false;
        --*item;
        break;
    case CART_KEY_DOWN:
        if (*item + 1u >= total) return false;
        ++*item;
        break;
    default:
        (void)turn(ui, list, key == CART_KEY_LEFT ? -1 : 1);
        return true;
    }
    list->first = *item / rows * rows;
    return true;
}

static void press_focus(cart_ui_lvgl_t *ui)
{
    const uint32_t i = ui->focus.node != 0u ? find(&ui->tree, ui->focus.node) : NO_NODE;
    if (i == NO_NODE || !all_up(&ui->tree, &ui->tree.node[i], true)) return;
    node_t *n = &ui->tree.node[i];
    ui->touch.pill = n->pills != 0u ? (n->value + 1u) % n->pills : 0u;
    tapped(ui, n);
}

bool cart_ui_lvgl_key(cart_ui_lvgl_t *ui, uint32_t key)
{
    const bool select = key == CART_KEY_SELECT;
    if (!ui->keys || ui->notice || (ui->focus.node == 0u && ui->focus.list == 0u) || has_canvas(ui) ||
        !(select || key == CART_KEY_UP || key == CART_KEY_DOWN || key == CART_KEY_LEFT || key == CART_KEY_RIGHT)) {
        return false;
    }
    const bool was = uil_mem_for_app(true);
    ui->focus.chosen = true;
    const uint32_t f = ui->focus.node != 0u ? find(&ui->tree, ui->focus.node) : NO_NODE;
    if (select) {
        press_focus(ui);
    } else if (f != NO_NODE && ui->tree.node[f].kind == CART_UI_STEP_ROW &&
               (key == CART_KEY_LEFT || key == CART_KEY_RIGHT)) {
        if (all_up(&ui->tree, &ui->tree.node[f], true)) {
            (void)post(ui, CART_UI_EV_STEP, ui->focus.node, key == CART_KEY_LEFT ? -1 : 1, 0u, 0u);
        }
    } else {
        const uint32_t l = ui->focus.list != 0u ? find(&ui->tree, ui->focus.list) : NO_NODE;
        if (l == NO_NODE || !move_in_list(ui, &ui->tree.node[l], key)) {
            const uint32_t i = find(&ui->tree, ui->focus.node);
            const node_t *to = i != NO_NODE ? neighbour(ui, &ui->tree.node[i], key) : NULL;
            if (to) focus_on(ui, to);
        }
        settle(ui);
        send_requests(ui);
    }
    (void)uil_mem_for_app(was);
    return true;
}

static const node_t *key_bar(const tree_t *t, uint32_t layer)
{
    for (uint32_t i = 0u; i < t->count; ++i) {
        const node_t *n = &t->node[i];
        if (n->kind == CART_UI_KEY_BAR && all_up(t, n, false) && in_layer(t, n, layer)) return n;
    }
    return NULL;
}

static bool moves_focus(uint32_t key)
{
    return key == CART_KEY_UP || key == CART_KEY_DOWN || key == CART_KEY_LEFT || key == CART_KEY_RIGHT ||
           key == CART_KEY_SELECT;
}

bool cart_ui_lvgl_soft_key(cart_ui_lvgl_t *ui, uint32_t nth)
{
    if (ui->notice) return false;
    const tree_t *t = &ui->tree;
    const uint32_t front = front_sheet(t);
    const node_t *bar = key_bar(t, front);
    /* A card without a bar of its own is worked by the arrows of the one below. */
    const bool below = !bar && front != 0u;
    if (below) bar = key_bar(t, 0u);
    if (!bar) return false;
    for (uint32_t i = 0u; i < t->count; ++i) {
        const node_t *n = &t->node[i];
        if (n->parent != bar->id || n->kind != CART_UI_ROW_BTN || nth-- != 0u) continue;
        if (below && !moves_focus(n->key)) return false;
        if (n->text_len[0] != 0u && all_up(t, n, false) && all_up(t, n, true)) press_button(ui, n);
        break;
    }
    return true;
}

const char *cart_ui_lvgl_scene(const cart_ui_lvgl_t *ui)
{
    const tree_t *t = &ui->tree;
    if (ui->notice) return "";
    for (uint32_t i = 0u; i < t->count; ++i) {
        if (is_sheet(t->node[i].kind) && all_up(t, &t->node[i], false)) return "";
    }
    return screen_of(t) ? t->scene : "";
}

uint32_t cart_ui_lvgl_clear_every(const cart_ui_lvgl_t *ui)
{
    const node_t *screen = screen_of(&ui->tree);
    return screen ? screen->clear_every : CART_UI_CLEAR_AUTO;
}

bool cart_ui_lvgl_focused(const cart_ui_lvgl_t *ui, const char *needle)
{
    const uint32_t i = ui->focus.node != 0u ? find(&ui->tree, ui->focus.node) : NO_NODE;
    lv_obj_t *o = NULL;
    return i != NO_NODE && has_text(ui->tree.node[i].obj, needle, &o);
}

/* ---- Drawing ---- */

#define INK_BELOW 240u /* in two tones: whatever is touched is ink, or thin strokes look pale on paper */

/* The pictures of the application, the only places that may be grey. */
#define GREY_MAX 16u

typedef struct {
    lv_area_t at[GREY_MAX];
    bool      fine[GREY_MAX]; /* false below a sheet, for a while, and in a panel */
    uint32_t  count;
} grey_t;

static void find_grey(const cart_ui_lvgl_t *ui, grey_t *out)
{
    out->count = 0u;
    const tree_t *t = &ui->tree;
    const uint32_t front = front_sheet(t);
    for (uint32_t i = 0u; i < t->count && !ui->notice && out->count < GREY_MAX; ++i) { /* they lie over the pictures */
        const node_t *n = &t->node[i];
        if (n->panel == 0u || !all_up(t, n, false)) continue;
        out->fine[out->count] = false;
        lv_obj_get_coords(n->body, &out->at[out->count++]);
    }
    for (uint32_t i = 0u; i < t->count && !ui->notice && out->count < GREY_MAX; ++i) {
        const node_t *n = &t->node[i];
        if ((n->kind != CART_UI_CANVAS && n->kind != CART_UI_IMAGE) || !all_up(t, n, false)) continue;
        out->fine[out->count] = front == 0u || is_inside(t, n->id, front);
        lv_obj_get_coords(n->obj, &out->at[out->count++]);
    }
}

/* Smooth edges cost a slow refresh on paper and look pale there. */
static void sharpen(const cart_ui_lvgl_t *ui, const lv_area_t *a, uint8_t *pixels, uint32_t stride)
{
    grey_t grey;
    find_grey(ui, &grey);
    for (int32_t y = a->y1; y <= a->y2; ++y, pixels += stride) {
        for (int32_t x = a->x1, end; x <= a->x2; x = end) {
            bool keep = false, in = false;
            uint8_t ink = INK_BELOW;
            end = a->x2 + 1;
            for (uint32_t i = 0u; i < grey.count && !in; ++i) {
                const lv_area_t *g = &grey.at[i];
                if (y < g->y1 || y > g->y2 || x > g->x2) continue;
                if (x < g->x1) {
                    if (g->x1 < end) end = g->x1;
                } else {
                    in = true;
                    keep = grey.fine[i];
                    ink = 128u; /* a light picture stays light */
                    if (g->x2 + 1 < end) end = g->x2 + 1;
                }
            }
            for (int32_t i = x; i < end && !keep; ++i) pixels[i - a->x1] = pixels[i - a->x1] < ink ? 0u : 255u;
        }
    }
}

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *pixels)
{
    cart_ui_lvgl_t *ui = (cart_ui_lvgl_t *)lv_display_get_user_data(d);
    const cart_panel_t *p = &ui->cfg.panel;
    const int32_t w = lv_area_get_width(a);
    const uint32_t stride = lv_draw_buf_width_to_stride((uint32_t)w, LV_COLOR_FORMAT_L8);
    if (ui->cfg.two_tone) sharpen(ui, a, pixels, stride);
    p->flush(p->ctx, (uint16_t)a->x1, (uint16_t)a->y1, (uint16_t)w, (uint16_t)lv_area_get_height(a), pixels,
             stride, lv_display_flush_is_last(d), ui->hint);
    lv_display_flush_ready(d);
}

/* Draws the moving picture if one is in sight. Returns when to look again. */
static uint32_t tick_visual(cart_ui_lvgl_t *ui, uint64_t now)
{
    if (!ui->visual || ui->notice) return CART_UI_LVGL_IDLE;
    const tree_t *t = &ui->tree;
    const node_t *n = NULL;
    for (uint32_t i = 0u; i < t->count && !n; ++i) {
        if (t->node[i].kind == CART_UI_VISUAL && all_up(t, &t->node[i], false)) n = &t->node[i];
    }
    if (!n || front_sheet(t) != 0u) return CART_UI_LVGL_IDLE;
    lv_area_t at, over;
    lv_obj_get_coords(n->obj, &at);
    if (ui->level) {
        lv_obj_get_coords(ui->level, &over);
        if (over.y2 >= at.y1) return CART_UI_LVGL_IDLE; /* back when that is gone */
    }
    if (now < ui->picture_at && !ui->stale) return (uint32_t)((ui->picture_at - now + 999u) / 1000u);
    const bool stale = ui->stale;
    ui->stale = false;
    const bool moves = uil_visual_draw(ui->visual, &ui->cfg.panel, &at, n->value, (uint32_t)(now / 1000u), stale);
    const uint32_t wait = moves ? PICTURE_MS : LOOK_MS;
    ui->picture_at = now + (uint64_t)wait * 1000u;
    /* Sound and keys come first: the time a picture took is not made up for. */
    return wait;
}

static uint32_t tick_level(cart_ui_lvgl_t *ui, uint64_t now)
{
    if (!ui->level) return CART_UI_LVGL_IDLE;
    if (now < ui->level_until) return (uint32_t)((ui->level_until - now + 999u) / 1000u);
    lv_obj_delete(ui->level);
    ui->level = NULL;
    ui->dirty = true;
    return CART_UI_LVGL_IDLE;
}

void cart_ui_lvgl_sleep(cart_ui_lvgl_t *ui, bool on)
{
    ui->asleep = on;
    ui->stale = true;
}

void cart_ui_lvgl_redraw(cart_ui_lvgl_t *ui, cart_refresh_hint_t hint)
{
    lv_obj_invalidate(lv_display_get_screen_active(ui->display));
    ui->dirty = ui->stale = true;
    if (hint > ui->hint) ui->hint = hint;
}

/* Where a title ends at the upper edge, and makes the title leave room. */
static void place_battery(cart_ui_lvgl_t *ui)
{
    lv_obj_update_layout(lv_display_get_screen_active(ui->display));
    if (ui->battery) lv_obj_update_layout(ui->battery);
    const int32_t width = ui->battery ? lv_obj_get_width(ui->battery) : 0;
    bool there = false, covered = false;
    for (uint32_t i = 0u; i < ui->tree.count; ++i) {
        const node_t *n = &ui->tree.node[i];
        const bool sheet = is_sheet(n->kind);
        if (!sheet && n->kind != CART_UI_TOP_BAR) continue;
        const bool up = all_up(&ui->tree, n, false);
        lv_area_t a;
        lv_obj_get_coords(sheet ? n->body : n->obj, &a);
        if (sheet) {
            covered = covered || (up && a.y1 < ui->text_h);
            continue;
        }
        const bool top = up && a.y1 == 0;
        const int32_t right = ui->pad + (top ? width : 0);
        if (lv_obj_get_style_pad_right(n->obj, LV_PART_MAIN) != right) lv_obj_set_style_pad_right(n->obj, right, 0);
        there = there || top;
    }
    if (ui->battery) set_hidden(ui->battery, !there || covered);
}

/* A menu over a full screen brings the bar along. */
static void place_status(cart_ui_lvgl_t *ui)
{
    if (!ui->bar) place_battery(ui);
    else if (ui->tree.count != 0u) set_hidden(ui->bar, is_full(ui) && front_sheet(&ui->tree) == 0u);
}

uint32_t cart_ui_lvgl_tick(cart_ui_lvgl_t *ui)
{
    bool waiting;
    const uint64_t now = ui->cfg.sys.now_us(ui->cfg.sys.ctx);
    uint32_t wait = tick_level(ui, now);
    if (ui->tree.count != 0u) send_requests(ui);
    waiting = ui->resized;
    for (uint32_t i = 0u; i < ui->tree.count; ++i) waiting = waiting || ui->tree.node[i].ask;
    if (ui->asleep) return waiting ? 10u : wait;
    if (ui->dirty && ui->items_by > now && !ui->notice && !ui->level) return LV_MIN(wait, (uint32_t)((ui->items_by - now + 999u) / 1000u));
    ui->items_by = 0u;
    if (ui->dirty && (ui->tree.count != 0u || ui->notice || ui->level)) {
        ui->dirty = false;
        place_status(ui);
        if (ui->hint >= CART_REFRESH_QUALITY) lv_obj_invalidate(lv_display_get_screen_active(ui->display));
        lv_refr_now(ui->display);
        ui->hint = CART_REFRESH_AUTO;
    }
    const uint32_t visual = tick_visual(ui, now);
    if (visual < wait) wait = visual;
    if (waiting && wait > 10u) wait = 10u;
    const node_t *n = ui->touch.down && !ui->touch.moved && !ui->touch.long_sent && !ui->touch.told ? pressed(ui) : NULL;
    if (n && input_of(n)) {
        if (now < ui->touch.since_us + LONG_PRESS_MS * 1000u) {
            return LV_MIN(wait, (uint32_t)((ui->touch.since_us + LONG_PRESS_MS * 1000u - now + 999u) / 1000u));
        }
        const bool was = uil_mem_for_app(true);
        const bool again = uil_input_hold(n->input);
        (void)uil_mem_for_app(was);
        if (!again) {
            ui->touch.long_sent = true;
            return wait;
        }
        ui->dirty = true;
        ui->touch.since_us = now - (LONG_PRESS_MS - REPEAT_MS) * 1000u;
        return 0u;
    }
    if (n && (n->kind == CART_UI_ROW_BTN || n->kind == CART_UI_CANVAS || n->kind == CART_UI_IMAGE)) {
        const uint64_t held = (now - ui->touch.since_us) / 1000u;
        const uint32_t left = held < LONG_PRESS_MS ? (uint32_t)(LONG_PRESS_MS - held) : 0u;
        if (left != 0u) return left < wait ? left : wait;
        ui->touch.long_sent = true;
        unpress(ui);
        if (ui->touch.mode == 1u) {
            ui->touch.told = true;
            tell(ui, n, CART_UI_TOUCH_HOLD);
            return 0u;
        }
        (void)post(ui, CART_UI_EV_LONG_PRESS, n->id, 0, 0u, 0u);
        return 0u;
    }
    return wait;
}

void cart_ui_lvgl_level(cart_ui_lvgl_t *ui, const char *name, uint32_t percent)
{
    if (ui->level) lv_obj_delete(ui->level);
    lv_obj_t *o = flex(lv_display_get_layer_top(ui->display), 0u, LV_FLEX_FLOW_ROW);
    ui->level = o;
    ui->level_until = ui->cfg.sys.now_us(ui->cfg.sys.ctx) + LEVEL_MS * 1000u;
    ui->dirty = true;
    lv_obj_set_size(o, LV_PCT(100), ui->text_h);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(o, ui->pad, 0);
    lv_obj_set_style_pad_column(o, ui->pad * 2, 0);
    fill(o, BLACK);
    lv_obj_t *l = label(ui, o, FONT_BODY);
    lv_obj_set_width(l, LV_SIZE_CONTENT);
    lv_obj_set_style_text_color(l, WHITE, 0);
    lv_label_set_text(l, name);
    lv_obj_t *track = box(o, 0u);
    lv_obj_set_height(track, ui->text_h / 2);
    lv_obj_set_flex_grow(track, 1);
    border(track, ui->line, LV_BORDER_SIDE_FULL);
    lv_obj_set_style_border_color(track, WHITE, 0);
    lv_obj_t *bar = box(track, 0u);
    lv_obj_set_size(bar, LV_PCT((int32_t)LV_MIN(percent, 100u)), LV_PCT(100));
    fill(bar, WHITE);
    l = label(ui, o, FONT_BODY);
    lv_obj_set_width(l, LV_SIZE_CONTENT);
    lv_obj_set_style_text_color(l, WHITE, 0);
    lv_label_set_text_fmt(l, "%" LV_PRIu32 "%%", percent);
}

void cart_ui_lvgl_battery(cart_ui_lvgl_t *ui, uint32_t percent, const char *note)
{
    if (ui->battery) lv_obj_delete(ui->battery);
    ui->battery = NULL;
    ui->dirty = true;
    if (percent > 100u) return;
    lv_obj_t *o = flex(ui->bar ? ui->bar : lv_display_get_layer_top(ui->display), 0u, LV_FLEX_FLOW_ROW);
    ui->battery = o;
    lv_obj_set_size(o, LV_SIZE_CONTENT, ui->bar ? LV_PCT(100) : ui->text_h - ui->line);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (!ui->bar) {
        lv_obj_move_to_index(o, 0); /* below what the host shows for a moment */
        lv_obj_align(o, LV_ALIGN_TOP_RIGHT, 0, 0);
        lv_obj_set_style_pad_hor(o, ui->pad, 0);
        fill(o, WHITE);
    }
    lv_obj_t *l = label(ui, o, FONT_NAME);
    lv_obj_set_width(l, LV_SIZE_CONTENT);
    lv_label_set_text_fmt(l, "%s%s%" LV_PRIu32 "%%", note ? note : "", note ? " " : "", percent);
    const int32_t h = ui->font[FONT_NAME].lv.line_height * 3 / 5, w = h * 2, gap = ui->line + 1;
    lv_obj_t *cell = box(o, 0u);
    lv_obj_set_size(cell, w, h);
    lv_obj_set_style_margin_left(cell, ui->bar ? ui->pad / 2 : ui->pad, 0);
    border(cell, ui->line, LV_BORDER_SIDE_FULL);
    lv_obj_t *left = box(cell, 0u);
    const int32_t room = w - 2 * gap, full = room * (int32_t)percent / 100;
    lv_obj_set_pos(left, 1, 1);
    lv_obj_set_size(left, full != 0 || percent == 0u ? full : 1, h - 2 * gap);
    fill(left, BLACK);
    lv_obj_t *nub = box(o, 0u);
    lv_obj_set_size(nub, ui->line * 2, h / 2);
    fill(nub, BLACK);
}

static void draw_play(lv_event_t *e)
{
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    lv_draw_triangle_dsc_t d;
    lv_draw_triangle_dsc_init(&d);
    d.color = BLACK;
    d.p[0] = (lv_point_precise_t){a.x1, a.y1};
    d.p[1] = (lv_point_precise_t){a.x1, a.y2};
    d.p[2] = (lv_point_precise_t){a.x2, (a.y1 + a.y2) / 2};
    lv_draw_triangle(lv_event_get_layer(e), &d);
}

/* Of a picture 24 wide and high, in sixteenths: waves over a dot. */
static bool in_waves(int32_t x, int32_t y)
{
    const int32_t dx = x - 12 * 16, dy = 20 * 16 - y, r = dx * dx + dy * dy;
    if (r <= 36 * 36) return true;
    if (dy < 0 || dx > dy || -dx > dy) return false;
    return (r >= 82 * 82 && r <= 122 * 122) || (r >= 168 * 168 && r <= 208 * 208) || (r >= 254 * 254 && r <= 294 * 294);
}

/* And an aeroplane from above. */
static bool in_plane(int32_t x, int32_t y)
{
    static const int16_t p[][2] = { /* in tenths */
        {110, 20}, {125, 20}, {135, 35}, {135, 90}, {215, 140}, {215, 160}, {135, 135}, {135, 190}, {155, 205}, {155, 220},
        {118, 210}, {80, 220}, {80, 205}, {100, 190}, {100, 135}, {20, 160}, {20, 140}, {100, 90}, {100, 35}
    };
    const uint32_t n = sizeof(p) / sizeof(p[0]);
    bool in = false;
    for (uint32_t i = 0u, k = n - 1u; i < n; k = i++) {
        const int32_t x0 = p[i][0] * 16, y0 = p[i][1] * 16, x1 = p[k][0] * 16, y1 = p[k][1] * 16;
        if ((y0 > y * 10) != (y1 > y * 10) && x * 10 < (x1 - x0) * (y * 10 - y0) / (y1 - y0) + x0) in = !in;
    }
    return in;
}

static void draw_network(lv_event_t *e)
{
    const cart_ui_lvgl_t *ui = (const cart_ui_lvgl_t *)lv_event_get_user_data(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    const int32_t side = lv_area_get_width(&a);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = BLACK;
    for (int32_t y = 0; y < side; ++y) {
        for (int32_t x = 0, from = -1; x <= side; ++x) {
            const int32_t px = (2 * x + 1) * 24 * 8 / side, py = (2 * y + 1) * 24 * 8 / side;
            const bool in = x < side && (ui->radio == CART_UI_LVGL_ONLINE ? in_waves(px, py) : in_plane(px, py));
            if (in && from < 0) from = x;
            if (in || from < 0) continue;
            const lv_area_t run = {a.x1 + from, a.y1 + y, a.x1 + x - 1, a.y1 + y};
            lv_draw_rect(lv_event_get_layer(e), &d, &run);
            from = -1;
        }
    }
}

/* Time, what plays, the network and the battery. */
static void make_bar(cart_ui_lvgl_t *ui)
{
    const int32_t high = ui->font[FONT_NAME].lv.line_height;
    lv_obj_t *o = flex(lv_display_get_layer_top(ui->display), 0u, LV_FLEX_FLOW_ROW);
    ui->bar = o;
    ui->bar_h = high + ui->pad / 2;
    ui->minute = -1;
    lv_obj_set_size(o, LV_PCT(100), ui->bar_h);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(o, ui->pad, 0);
    lv_obj_set_style_pad_column(o, ui->pad / 2, 0);
    fill(o, WHITE);
    border(o, 1, LV_BORDER_SIDE_BOTTOM);
    ui->clock = label(ui, o, FONT_NAME);
    lv_obj_set_width(ui->clock, LV_SIZE_CONTENT);
    lv_obj_set_style_margin_right(ui->clock, ui->pad / 2, 0);
    set_hidden(ui->clock, true);
    ui->play = box(o, 0u);
    lv_obj_set_size(ui->play, high * 2 / 5, high / 2);
    lv_obj_add_event_cb(ui->play, draw_play, LV_EVENT_DRAW_MAIN, NULL);
    set_hidden(ui->play, true);
    ui->playing = label(ui, o, FONT_NAME);
    lv_label_set_long_mode(ui->playing, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(ui->playing, high);
    lv_obj_set_flex_grow(ui->playing, 1);
    ui->network = box(o, 0u);
    lv_obj_set_size(ui->network, high * 4 / 5, high * 4 / 5);
    lv_obj_set_style_margin_right(ui->network, ui->pad / 2, 0);
    lv_obj_add_event_cb(ui->network, draw_network, LV_EVENT_DRAW_MAIN, ui);
    set_hidden(ui->network, true);
}

void cart_ui_lvgl_network(cart_ui_lvgl_t *ui, cart_ui_lvgl_network_t now)
{
    if (!ui->bar || now == ui->radio) return;
    ui->radio = now;
    ui->dirty = true;
    set_hidden(ui->network, now == CART_UI_LVGL_NO_RADIO);
    lv_obj_invalidate(ui->network);
}

void cart_ui_lvgl_clock(cart_ui_lvgl_t *ui, int32_t minute)
{
    if (!ui->bar || minute == ui->minute) return;
    ui->minute = minute;
    ui->dirty = true;
    set_hidden(ui->clock, minute < 0);
    if (minute >= 0) lv_label_set_text_fmt(ui->clock, "%02d:%02d", (int)(minute / 60 % 24), (int)(minute % 60));
}

void cart_ui_lvgl_playing(cart_ui_lvgl_t *ui, const char *name)
{
    if (!ui->bar || strcmp(lv_label_get_text(ui->playing), name ? name : "") == 0) return;
    ui->dirty = true;
    set_hidden(ui->play, !name || name[0] == '\0');
    lv_label_set_text(ui->playing, name ? name : "");
}

void cart_ui_lvgl_notice(cart_ui_lvgl_t *ui, const char *title, const char *text)
{
    if (ui->notice) lv_obj_delete(ui->notice);
    ui->notice = NULL;
    ui->dirty = true;
    if (!title) return;
    lv_obj_t *o = flex(lv_display_get_layer_top(ui->display), 0u, LV_FLEX_FLOW_COLUMN);
    ui->notice = o;
    lv_obj_set_size(o, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(o, ui->pad * 2, 0);
    lv_obj_set_style_pad_row(o, ui->pad, 0);
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
    fill(o, WHITE);
    lv_label_set_text(label(ui, o, FONT_TITLE), title);
    lv_label_set_text(label(ui, o, FONT_BODY), text ? text : "");
}

/* ---- Replay and tests ---- */

bool cart_ui_lvgl_find(cart_ui_lvgl_t *ui, const char *needle, int32_t *out_x, int32_t *out_y)
{
    lv_obj_t *o = NULL;
    for (uint32_t i = 0u; i < ui->tree.count && out_x && out_y && !ui->notice; ++i) {
        const node_t *n = &ui->tree.node[i];
        if (input_of(n) && all_up(&ui->tree, n, false) && uil_input_find(n->input, needle, out_x, out_y)) return true;
    }
    lv_obj_t *from = ui->notice ? ui->notice : lv_display_get_screen_active(ui->display);
    lv_obj_t *status = ui->notice ? NULL : ui->bar ? ui->bar : ui->battery;
    if (!(ui->level && has_text(ui->level, needle, &o)) && !has_text(from, needle, &o) &&
        !has_text(status, needle, &o)) {
        return false;
    }
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    if (out_x) *out_x = (a.x1 + a.x2) / 2;
    if (out_y) *out_y = (a.y1 + a.y2) / 2;
    return true;
}

void cart_ui_lvgl_stats(const cart_ui_lvgl_t *ui, cart_ui_lvgl_stats_t *out)
{
    *out = (cart_ui_lvgl_stats_t){
        .nodes = ui->tree.count, .app_bytes = uil_mem_used(true), .app_estimate = ui->tree.estimate,
        .base_bytes = uil_mem_used(false)
    };
}

/* ---- Setup ---- */

static bool start_lvgl(cart_ui_lvgl_t *ui)
{
    const cart_panel_t *p = &ui->cfg.panel;
    lv_init();
    lv_tick_set_cb(tick_ms);
    ui->display = lv_display_create(p->width, p->height);
    if (!ui->display) return false;
    lv_display_set_color_format(ui->display, LV_COLOR_FORMAT_L8);
    lv_display_set_user_data(ui->display, ui);
    lv_display_set_flush_cb(ui->display, flush);
    lv_display_set_dpi(ui->display, p->dpi);
    const uint32_t chunk = (uint32_t)p->width * UIL_CHUNK_ROWS;
    lv_display_set_buffers(ui->display, ui->buffers + chunk, NULL, (uint32_t)p->width * (p->height / 8u + 1u),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    if (!uil_surfaces_init(&ui->surfaces, ui->buffers, chunk)) return false;
    lv_obj_t *root = lv_display_get_screen_active(ui->display);
    lv_obj_remove_flag(root, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
    fill(root, WHITE);
    lv_obj_delete(box(root, 0u)); /* what the root keeps from its first child is not an application's */
    return true;
}

cart_err_t cart_ui_lvgl_create(const cart_ui_lvgl_cfg_t *cfg, cart_ui_lvgl_t **out)
{
    if (!cfg || !out || !cfg->panel.flush || (cfg->app_bytes != 0u && cfg->app_bytes < 4096u) || cfg->panel.width < 64u || cfg->panel.height < 64u ||
        cfg->panel.dpi < 60u) {
        return CART_ERR_INVALID;
    }
    if (lv_is_initialized()) return CART_ERR_BUSY;
    cart_ui_lvgl_t *ui = (cart_ui_lvgl_t *)cfg->sys.alloc_fn(cfg->sys.ctx, sizeof(*ui));
    if (!ui) return CART_ERR_NOMEM;
    memset(ui, 0, sizeof(*ui));
    ui->cfg = *cfg;
    if (ui->cfg.app_bytes == 0u) ui->cfg.app_bytes = CART_UI_LVGL_APP_BYTES;
    if (!ui->cfg.fallback) ui->cfg.fallback = LV_FONT_DEFAULT;
    ui->compact = cfg->panel.height <= CART_UI_COMPACT_HEIGHT;
    ui->keys = (cfg->panel.caps & (uint32_t)CART_UI_CAP_KEYS) != 0u;
    const cart_panel_t *p = &cfg->panel;
    if (cfg->listen.read) ui->visual = uil_visual_create(&cfg->sys, &cfg->listen, p->width);
    if (cfg->listen.read && !ui->visual) {
        cfg->sys.free_fn(cfg->sys.ctx, ui);
        return CART_ERR_NOMEM;
    }
    ui->buffers = (uint8_t *)cfg->sys.alloc_fn(
        cfg->sys.ctx, (size_t)p->width * ((size_t)UIL_CHUNK_ROWS + p->height / 8u + 1u));
    if (!ui->buffers) {
        uil_visual_destroy(ui->visual);
        cfg->sys.free_fn(cfg->sys.ctx, ui);
        return CART_ERR_NOMEM;
    }
    const uint16_t body = ui->compact ? 12u : (uint16_t)(p->dpi / 10u);
    const uint16_t title = ui->compact ? body : (uint16_t)(body * 3u / 2u);
    const uint16_t name = ui->compact ? body : (uint16_t)(body * 6u / 5u);
    const uint16_t caption = ui->compact ? body : (uint16_t)(body * 4u / 5u);
    uil_font_init(&ui->font[FONT_BODY], cfg->font, body, ui->cfg.fallback);
    uil_font_init(&ui->font[FONT_TITLE], cfg->font, title, ui->cfg.fallback);
    uil_font_init(&ui->font[FONT_CAPTION], cfg->font, caption, ui->cfg.fallback);
    uil_font_init(&ui->font[FONT_NAME], cfg->font, name, ui->cfg.fallback);
    const int32_t line = ui->font[FONT_BODY].lv.line_height, small = ui->font[FONT_CAPTION].lv.line_height;
    ui->pad = ui->compact ? line / 4 : line / 2;
    ui->text_h = ui->compact ? line : line + small + ui->pad;
    /* Nine millimetres, whatever the panel. */
    const int32_t finger = (p->caps & (uint32_t)CART_UI_CAP_TOUCH) != 0u && !ui->compact ? (p->dpi * 90 + 253) / 254 : 0;
    ui->row_h = LV_MAX(ui->text_h, finger);
    ui->radius = ui->compact ? 0 : ui->pad / 2;
    ui->footer_h = ui->compact ? 0 : small + ui->pad / 2;
    ui->line = ui->compact ? 1 : 2;
    ui->glyph = (int32_t)(ui->compact ? CART_ICON_SIDE / 2u : CART_ICON_SIDE);
    ui->tile = ui->glyph * 4 / 3;
    tick_sys = cfg->sys;
    uil_mem_begin(&cfg->sys);
    if (!start_lvgl(ui)) {
        cart_ui_lvgl_destroy(ui);
        return CART_ERR_NOMEM;
    }
    if (cfg->status_bar) make_bar(ui);
    *out = ui;
    return CART_OK;
}

void cart_ui_lvgl_destroy(cart_ui_lvgl_t *ui)
{
    if (!ui) return;
    clear(ui);
    const cart_sys_hal_t sys = ui->cfg.sys;
    lv_deinit();
    uil_mem_end();
    uil_visual_destroy(ui->visual);
    sys.free_fn(sys.ctx, ui->buffers);
    sys.free_fn(sys.ctx, ui);
}
