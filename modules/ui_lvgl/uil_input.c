/* CART_UI_TEXT_INPUT: a few lines of text, and below them keys for Latin letters,
 * pinyin and punctuation. Keys are drawn, not widgets, so they cost next to nothing. */
#include "ui_lvgl_priv.h"

#include "uil_pinyin_table.h"

#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define SYLLABLES ((uint32_t)COUNT(syllables))

enum { KEY_ROWS = 4, FOUND_MAX = 160, CHOICES = 8, SPELL_MAX = 24, UNITS = 20 /* in a row */, NO_KEY = 255 };
enum { TYPE = 0, SHIFT, ERASE, SIGNS, LANGUAGE, SPACE, ENTER };

typedef struct {
    const char *text;
    uint8_t     units;
    uint8_t     does;
} key_t;

#define K(t) {t, 2u, TYPE}
static const key_t letters[3][10] = {
    {K("q"), K("w"), K("e"), K("r"), K("t"), K("y"), K("u"), K("i"), K("o"), K("p")},
    {K("a"), K("s"), K("d"), K("f"), K("g"), K("h"), K("j"), K("k"), K("l")},
    {{"大写", 3u, SHIFT}, K("z"), K("x"), K("c"), K("v"), K("b"), K("n"), K("m"), {"删除", 3u, ERASE}}
};
static const key_t signs[3][10] = {
    {K("1"), K("2"), K("3"), K("4"), K("5"), K("6"), K("7"), K("8"), K("9"), K("0")},
    {K("、"), K("；"), K("："), K("“"), K("”"), K("（"), K("）"), K("《"), K("》")},
    {{"……", 3u, TYPE}, K("-"), K("/"), K("+"), K("="), K("%"), K("@"), K("#"), {"删除", 3u, ERASE}}
};
static const key_t latin_signs[10] = {K(";"), K(":"), K("'"), K("\""), K("("), K(")"), K("["), K("]"), K("_")};
static const key_t plain_signs[2][10] = {
    {K(";"), K(":"), K("("), K(")"), K("["), K("]"), K("{"), K("}"), K("_")},
    {{"'", 3u, TYPE}, K("-"), K("/"), K("+"), K("="), K("%"), K("@"), K("#"), {"删除", 3u, ERASE}}
};
static const key_t last[3][6] = {
    {{"符号", 3u, SIGNS}, {"中文", 3u, LANGUAGE}, K("，"), {"空格", 7u, SPACE}, K("。"), {"换行", 3u, ENTER}},
    {{"符号", 3u, SIGNS}, {"英文", 3u, LANGUAGE}, K(","), {"space", 7u, SPACE}, K("."), {"换行", 3u, ENTER}},
    {{"符号", 3u, SIGNS}, {"-", 3u, TYPE}, K(","), {"空格", 7u, SPACE}, K("."), {"_", 3u, TYPE}}
};
static const key_t back_to_letters = {"字母", 3u, SIGNS};
static const char capital[26][2] = {"A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
                                    "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z"};
static const char *const usual[2][CHOICES] = {{"，", "。", "？", "！", "、", "：", "；", "～"},
                                              {",", ".", "?", "!", "'", "\"", "-", ":"}};
static const char *const plain_usual[2][CHOICES] = {{"!", "?", "@", "#", "$", "%", "&", "*"},
                                                    {"^", "|", "~", "`", "<", ">", "\\", "\""}}; /* with the signs */

struct uil_input {
    uil_input_look_t look;
    lv_obj_t *obj;
    lv_obj_t *label;
    char      text[CART_UI_TEXT_MAX + 1u];
    uint32_t  len;
    uint32_t  cursor; /* in bytes */
    bool      plain, latin, shift, other; /* other: the signs are up. plain is latin for good */
    char      spell[SPELL_MAX + 1u];
    uint32_t  spelt;  /* letters in it */
    uint32_t  used;   /* of these for what is found */
    uint16_t  found[FOUND_MAX];
    uint32_t  found_count, page; /* page: the first shown */
    char      choice[CHOICES][5];
    uint8_t   row, col; /* pressed. row 0: the line of choices, NO_KEY = none */
    union {
        lv_draw_rect_dsc_t  rect;
        lv_draw_label_dsc_t label;
    } dsc; /* too large for the stack in draw_keys */
};

/* ---- Pinyin ---- */

static bool starts(uint32_t at, const char *spell, uint32_t n) { return strncmp(syllables[at].name, spell, n) == 0; }

static uint32_t first_with(const char *spell, uint32_t n)
{
    uint32_t low = 0u, high = SYLLABLES;
    while (low < high) {
        const uint32_t mid = (low + high) / 2u;
        if (strncmp(syllables[mid].name, spell, n) < 0) low = mid + 1u;
        else high = mid;
    }
    return low;
}

static void take(uil_input_t *in, uint32_t syllable, uint32_t most)
{
    const uint32_t from = syllables[syllable].from;
    const uint32_t end = syllable + 1u < SYLLABLES ? syllables[syllable + 1u].from : (uint32_t)COUNT(characters);
    for (uint32_t i = from; i < end && i - from < most && in->found_count < FOUND_MAX; ++i) {
        in->found[in->found_count++] = characters[i];
    }
}

static void show_choices(uil_input_t *in)
{
    for (uint32_t i = 0u; i < CHOICES; ++i) {
        const uint32_t c = in->page + i < in->found_count ? in->found[in->page + i] : 0u;
        char *to = in->choice[i];
        memset(to, 0, sizeof(in->choice[i]));
        if (c == 0u) continue;
        to[0] = (char)(0xE0u | c >> 12); /* all of them lie above U+0800 */
        to[1] = (char)(0x80u | (c >> 6 & 0x3Fu));
        to[2] = (char)(0x80u | (c & 0x3Fu));
    }
}

/* What begins the letters typed: a syllable, and behind it those it may still
 * become; or the most common of all that begin that way. */
static void look_up(uil_input_t *in)
{
    in->found_count = in->page = in->used = 0u;
    uint32_t at = SYLLABLES;
    for (uint32_t n = in->spelt; n != 0u && in->used == 0u; --n) {
        at = first_with(in->spell, n);
        if (at < SYLLABLES && starts(at, in->spell, n)) in->used = n;
    }
    if (in->used != 0u) {
        const bool whole = syllables[at].name[in->used] == '\0';
        if (whole) take(in, at++, FOUND_MAX);
        for (; (!whole || in->used == in->spelt) && at < SYLLABLES && starts(at, in->spell, in->used); ++at) {
            take(in, at, 2u);
        }
    }
    show_choices(in);
}

/* ---- Text ---- */

static uint32_t count_chars(const char *s, uint32_t n)
{
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < n; ++i) count += ((uint8_t)s[i] & 0xC0u) != 0x80u;
    return count;
}

static void cursor_area(const uil_input_t *in, lv_area_t *out) /* in the label */
{
    lv_point_t p;
    lv_label_get_letter_pos(in->label, count_chars(in->text, in->cursor), &p);
    *out = (lv_area_t){p.x, p.y, p.x + in->look.line - 1, p.y + in->look.font->line_height - 1};
}

/* The line with the cursor is in sight. */
static void follow(uil_input_t *in)
{
    lv_label_set_text_static(in->label, in->text);
    lv_obj_update_layout(in->label);
    lv_area_t c;
    cursor_area(in, &c);
    const int32_t high = lv_obj_get_height(lv_obj_get_parent(in->label)), y = lv_obj_get_y(in->label);
    if (high > 0 && c.y2 + y >= high) lv_obj_set_y(in->label, high - 1 - c.y2);
    else if (c.y1 + y < 0) lv_obj_set_y(in->label, -c.y1);
    lv_obj_invalidate(lv_obj_get_parent(in->label));
}

static void insert(uil_input_t *in, const char *s)
{
    const uint32_t n = (uint32_t)strlen(s);
    if (n == 0u || n > CART_UI_TEXT_MAX - in->len) return;
    memmove(in->text + in->cursor + n, in->text + in->cursor, in->len - in->cursor + 1u);
    memcpy(in->text + in->cursor, s, n);
    in->len += n;
    in->cursor += n;
    follow(in);
}

static void erase(uil_input_t *in)
{
    if (in->spelt != 0u) {
        in->spell[--in->spelt] = '\0';
        look_up(in);
        return;
    }
    uint32_t from = in->cursor;
    if (from == 0u) return;
    do --from;
    while (from != 0u && ((uint8_t)in->text[from] & 0xC0u) == 0x80u);
    memmove(in->text + from, in->text + in->cursor, in->len - in->cursor + 1u);
    in->len -= in->cursor - from;
    in->cursor = from;
    follow(in);
}

static void choose(uil_input_t *in, uint32_t nth)
{
    if (in->page + nth >= in->found_count) return;
    insert(in, in->choice[nth]);
    memmove(in->spell, in->spell + in->used, in->spelt - in->used + 1u);
    in->spelt -= in->used;
    look_up(in);
}

/* The letters themselves. */
static void leave_spelling(uil_input_t *in)
{
    if (in->spelt == 0u) return;
    insert(in, in->spell);
    in->spelt = 0u;
    in->spell[0] = '\0';
    look_up(in);
}

/* ---- Keys ---- */

static const key_t *key_at(const uil_input_t *in, uint32_t row, uint32_t col) /* rows from 1 */
{
    static const uint8_t cols[KEY_ROWS] = {10u, 9u, 9u, 6u};
    if (row == 0u || row > KEY_ROWS || col >= cols[row - 1u]) return NULL;
    if (row == KEY_ROWS) return col == 0u && in->other ? &back_to_letters : &last[in->plain ? 2 : in->latin ? 1 : 0][col];
    if (!in->other) return &letters[row - 1u][col];
    if (in->plain && row != 1u) return &plain_signs[row - 2u][col];
    return row == 2u && in->latin ? &latin_signs[col] : &signs[row - 1u][col];
}

static int32_t keys_top(const uil_input_t *in, const lv_area_t *at)
{
    return at->y2 + 1 - in->look.key_h * (KEY_ROWS + 1);
}

static bool key_area(const uil_input_t *in, uint32_t row, uint32_t col, lv_area_t *out)
{
    lv_area_t at;
    lv_obj_get_coords(in->obj, &at);
    const int32_t width = lv_area_get_width(&at);
    out->y1 = keys_top(in, &at) + (int32_t)row * in->look.key_h;
    out->y2 = out->y1 + in->look.key_h - 1;
    int32_t from = row == 2u ? 1 : 0, units = 2;
    if (row == 0u) {
        if (col >= CHOICES + 2u) return false;
        from = (int32_t)col * 2;
    } else {
        const key_t *k = key_at(in, row, col);
        if (!k) return false;
        for (uint32_t i = 0u; i < col; ++i) from += key_at(in, row, i)->units;
        units = k->units;
    }
    out->x1 = at.x1 + width * from / UNITS;
    out->x2 = at.x1 + width * (from + units) / UNITS - 1;
    return true;
}

/* The key a finger means: those at the ends of a row reach to the edge. */
static bool find_key(const uil_input_t *in, int32_t x, int32_t y, uint8_t *out_row, uint8_t *out_col)
{
    lv_area_t at, k;
    lv_obj_get_coords(in->obj, &at);
    const int32_t row = (y - keys_top(in, &at)) / in->look.key_h;
    if (y < keys_top(in, &at) || row > KEY_ROWS) return false;
    uint32_t col = 0u;
    while (key_area(in, (uint32_t)row, col + 1u, &k) && x >= k.x1) ++col;
    *out_row = (uint8_t)row;
    *out_col = (uint8_t)col;
    return true;
}

static const char *key_text(const uil_input_t *in, const key_t *k)
{
    const bool letter = k->does == TYPE && k->text[0] >= 'a' && k->text[0] <= 'z';
    return letter && in->shift ? capital[k->text[0] - 'a'] : k->text;
}

static const char *choice_text(const uil_input_t *in, uint32_t col)
{
    if (in->spelt == 0u && col >= CHOICES) return "";
    if (in->spelt == 0u) return in->plain ? plain_usual[in->other ? 1 : 0][col] : usual[in->latin ? 1 : 0][col];
    if (col < CHOICES) return in->choice[col];
    if (in->found_count <= CHOICES) return "";
    return col == CHOICES ? (in->page != 0u ? "<" : "") : in->page + CHOICES < in->found_count ? ">" : "";
}

static void press_choice(uil_input_t *in, uint32_t col)
{
    if (choice_text(in, col)[0] == '\0') return;
    if (in->spelt == 0u) {
        insert(in, choice_text(in, col));
    } else if (col < CHOICES) {
        choose(in, col);
    } else {
        in->page = col == CHOICES ? in->page - CHOICES : in->page + CHOICES;
        show_choices(in);
    }
}

static void press_key(uil_input_t *in, const key_t *k)
{
    const char *text = key_text(in, k);
    switch (k->does) {
    case TYPE:
        if (!in->latin && !in->shift && text[0] >= 'a' && text[0] <= 'z') {
            if (in->spelt == SPELL_MAX) return;
            in->spell[in->spelt++] = text[0];
            in->spell[in->spelt] = '\0';
            look_up(in);
            return;
        }
        if (in->found_count != 0u) choose(in, 0u);
        leave_spelling(in);
        insert(in, text);
        in->shift = false;
        break;
    case SHIFT:    in->shift = !in->shift; break;
    case ERASE:    erase(in); break;
    case SIGNS:    in->other = !in->other; break;
    case LANGUAGE:
        leave_spelling(in);
        in->latin = !in->latin;
        break;
    case SPACE:
        if (in->found_count != 0u) choose(in, 0u);
        else if (in->spelt != 0u) leave_spelling(in);
        else insert(in, " ");
        break;
    default:
        if (in->spelt != 0u) leave_spelling(in);
        else insert(in, "\n");
        break;
    }
}

/* ---- Drawing ---- */

static void draw_text(uil_input_t *in, lv_layer_t *layer, const lv_area_t *area, const char *text,
                      const lv_font_t *font, lv_color_t color)
{
    if (text[0] == '\0') return;
    lv_draw_label_dsc_t *d = &in->dsc.label;
    lv_draw_label_dsc_init(d);
    d->text = text; /* stays where it is */
    d->font = font;
    d->color = color;
    d->align = LV_TEXT_ALIGN_CENTER;
    const int32_t y = (area->y1 + area->y2 + 1 - font->line_height) / 2;
    const lv_area_t at = {area->x1, y, area->x2, y + font->line_height - 1};
    lv_draw_label(layer, d, &at);
}

static void draw_box(uil_input_t *in, lv_layer_t *layer, const lv_area_t *area, lv_color_t bg, int32_t border_w,
                     lv_color_t border_c, int32_t radius)
{
    lv_draw_rect_dsc_t *d = &in->dsc.rect;
    lv_draw_rect_dsc_init(d);
    d->bg_color = bg;
    d->border_width = border_w;
    d->border_color = border_c;
    d->radius = radius;
    lv_draw_rect(layer, d, area);
}

static void draw_spelling(uil_input_t *in, lv_layer_t *layer, const lv_area_t *at, int32_t top)
{
    lv_draw_label_dsc_t *l = &in->dsc.label;
    lv_draw_label_dsc_init(l);
    l->text = in->spell;
    l->font = in->look.small;
    l->color = lv_color_black();
    const int32_t x = at->x1 + in->look.radius + in->look.line;
    const lv_area_t spelling = {x, top + in->look.line * 2, at->x2, top + in->look.line * 2 + l->font->line_height - 1};
    lv_draw_label(layer, l, &spelling);
}

static void draw_keys(lv_event_t *e)
{
    uil_input_t *in = (uil_input_t *)lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_color_t black = lv_color_black(), white = lv_color_white();
    lv_area_t k;
    for (uint32_t row = 0u; row <= KEY_ROWS; ++row) {
        for (uint32_t col = 0u; key_area(in, row, col, &k); ++col) {
            const key_t *key = key_at(in, row, col);
            const bool held = in->row == row && in->col == col;
            const bool on = key && key->does == SHIFT && in->shift;
            const lv_area_t whole = k;
            if (key) lv_area_increase(&k, -in->look.line, -in->look.line);
            draw_box(in, layer, &k, held != on ? black : white, key ? in->look.line : 0, black, key ? in->look.radius : 0);
            k = whole;
            if (!key && in->spelt != 0u) k.y1 += in->look.small->line_height;
            const char *text = key ? key_text(in, key) : choice_text(in, col);
            const bool word = key && key->does != TYPE;
            draw_text(in, layer, &k, text, word ? in->look.small : in->look.font, held != on ? white : black);
        }
    }
    lv_area_t at;
    lv_obj_get_coords(in->obj, &at);
    const int32_t top = keys_top(in, &at);
    const lv_area_t edge = {at.x1, top, at.x2, top + in->look.line - 1};
    draw_box(in, layer, &edge, black, 0, black, 0);
    if (in->spelt != 0u) draw_spelling(in, layer, &at, top);
}

static void draw_cursor(lv_event_t *e)
{
    const uil_input_t *in = (const uil_input_t *)lv_event_get_user_data(e);
    lv_area_t at, c;
    lv_obj_get_coords(in->label, &at);
    cursor_area(in, &c);
    lv_area_move(&c, at.x1, at.y1);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_black();
    lv_draw_rect(lv_event_get_layer(e), &d, &c);
}

static void resized(lv_event_t *e) { follow((uil_input_t *)lv_event_get_user_data(e)); }

/* Only what changed: paper is slow. */
static void redraw(const uil_input_t *in, uint32_t from, uint32_t rows)
{
    lv_area_t at;
    lv_obj_get_coords(in->obj, &at);
    at.y1 = keys_top(in, &at) + (int32_t)from * in->look.key_h;
    at.y2 = at.y1 + (int32_t)rows * in->look.key_h - 1;
    lv_obj_invalidate_area(in->obj, &at);
}

static void redraw_key(const uil_input_t *in)
{
    lv_area_t k;
    if (in->row != NO_KEY && key_area(in, in->row, in->col, &k)) lv_obj_invalidate_area(in->obj, &k);
}

/* ---- Outside ---- */

uil_input_t *uil_input_create(lv_obj_t *obj, const uil_input_look_t *look)
{
    uil_input_t *in = (uil_input_t *)lv_malloc(sizeof(*in));
    LV_ASSERT_MALLOC(in);
    memset(in, 0, sizeof(*in));
    in->look = *look;
    in->obj = obj;
    in->row = in->col = NO_KEY;
    lv_obj_set_style_min_height(obj, look->key_h * (KEY_ROWS + 1) + look->font->line_height * 2, 0);
    lv_obj_set_style_pad_bottom(obj, look->key_h * (KEY_ROWS + 1) + look->line, 0);
    lv_obj_add_event_cb(obj, draw_keys, LV_EVENT_DRAW_MAIN, in);
    lv_obj_t *room = lv_obj_create(obj);
    lv_obj_remove_flag(room, (lv_obj_flag_t)(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_set_size(room, LV_PCT(100), LV_PCT(100));
    lv_obj_add_event_cb(room, resized, LV_EVENT_SIZE_CHANGED, in);
    in->label = lv_label_create(room);
    lv_obj_set_width(in->label, LV_PCT(100));
    lv_obj_set_style_text_font(in->label, look->font, 0);
    lv_obj_set_style_pad_right(in->label, look->line, 0); /* the cursor at the end of a line */
    lv_label_set_text_static(in->label, in->text);
    lv_obj_add_event_cb(in->label, draw_cursor, LV_EVENT_DRAW_POST, in);
    show_choices(in);
    return in;
}

void uil_input_set(uil_input_t *in, const uint8_t *text, size_t len)
{
    memcpy(in->text, text, len);
    in->text[len] = '\0';
    in->len = in->cursor = (uint32_t)len;
    in->spelt = 0u;
    in->spell[0] = '\0';
    look_up(in);
    follow(in);
    redraw(in, 0u, 1u);
}

void uil_input_plain(uil_input_t *in, bool on)
{
    leave_spelling(in);
    in->plain = in->latin = on;
    redraw(in, 0u, KEY_ROWS + 1u);
}

/* What is being spelt counts as it stands. */
const char *uil_input_get(uil_input_t *in, size_t *out_len)
{
    leave_spelling(in);
    redraw(in, 0u, 1u);
    *out_len = in->len;
    return in->text;
}

void uil_input_down(uil_input_t *in, int32_t x, int32_t y)
{
    uint8_t row = 0u, col = 0u;
    if (find_key(in, x, y, &row, &col)) {
        in->row = row;
        in->col = col;
        redraw_key(in);
        return;
    }
    lv_area_t at;
    lv_obj_get_coords(in->label, &at);
    lv_point_t p = {x - at.x1, y - at.y1};
    uint32_t nth = lv_label_get_letter_on(in->label, &p, false), i = 0u;
    for (; i < in->len && nth != 0u; --nth) {
        do ++i;
        while (((uint8_t)in->text[i] & 0xC0u) == 0x80u);
    }
    in->cursor = i;
    follow(in);
}

void uil_input_up(uil_input_t *in, int32_t x, int32_t y)
{
    uint8_t row = 0u, col = 0u;
    if (in->row == NO_KEY) return;
    redraw_key(in);
    const bool same = find_key(in, x, y, &row, &col) && row == in->row && col == in->col;
    const key_t *k = key_at(in, in->row, in->col);
    in->row = in->col = NO_KEY;
    if (!same) return;
    const bool shift = in->shift, other = in->other, latin = in->latin;
    if (row == 0u) press_choice(in, col);
    else press_key(in, k);
    redraw(in, 0u, shift != in->shift || other != in->other || latin != in->latin ? KEY_ROWS + 1u : 1u);
}

bool uil_input_hold(uil_input_t *in)
{
    const key_t *k = in->row != NO_KEY ? key_at(in, in->row, in->col) : NULL;
    if (!k || k->does != ERASE) return false;
    erase(in);
    redraw(in, 0u, 1u);
    return true;
}

bool uil_input_find(const uil_input_t *in, const char *text, int32_t *out_x, int32_t *out_y)
{
    lv_area_t k;
    for (uint32_t row = 0u; row <= KEY_ROWS; ++row) {
        for (uint32_t col = 0u; key_area(in, row, col, &k); ++col) {
            const key_t *key = key_at(in, row, col);
            if (strcmp(key ? key_text(in, key) : choice_text(in, col), text) != 0) continue;
            *out_x = (k.x1 + k.x2) / 2;
            *out_y = (k.y1 + k.y2) / 2;
            return true;
        }
    }
    return false;
}
