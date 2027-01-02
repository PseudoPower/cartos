#include "rdr_priv.h"

#include <string.h>

/* What lies over the text of a page: marks, the selection, the sign of a
 * bookmark. All of it in plain black, which paper shows at its best. The same
 * walk over the lines finds the character under a finger. */

/* ---- Lines of the page that is current in the session ---- */

static const rd_layout_t *layout_of(const rdr_doc_t *d)
{
    return d->in_session && !d->session.cur.missing ? &d->session.cur.layout : NULL;
}

static uint32_t lines_of(const rdr_doc_t *d, const rd_item_t **items)
{
    const rd_layout_t *l = layout_of(d);
    uint32_t n = 0u;
    if (!l || rd_layout_page_items(l, d->session.cur_page, items, &n) != IKB_OK) return 0u;
    return n;
}

/* ---- Pixels ---- */

typedef struct {
    rdr_page_t *page;
    int32_t     width, height;
} canvas_t;

/* Black, or the reverse of what is there. */
static void dot(const canvas_t *c, int32_t x, int32_t y, bool reverse)
{
    uint8_t *row = c->page->rows + (size_t)y * c->page->desc.stride;
    if (c->page->desc.fmt == CART_PIX_I1) {
        const uint8_t bit = (uint8_t)(0x80u >> (x & 7));
        row[x >> 3] = (uint8_t)(reverse ? row[x >> 3] ^ bit : row[x >> 3] & ~bit);
    } else if (c->page->desc.fmt == CART_PIX_I4) {
        const uint8_t half = (x & 1) == 0 ? 0xF0u : 0x0Fu;
        row[x >> 1] = (uint8_t)(reverse ? row[x >> 1] ^ half : row[x >> 1] & ~half);
    } else {
        row[x] = reverse ? (uint8_t)~row[x] : 0u;
    }
}

static void rect(const canvas_t *c, int32_t x0, int32_t y0, int32_t x1, int32_t y1, bool reverse)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > c->width) x1 = c->width;
    if (y1 > c->height) y1 = c->height;
    for (int32_t y = y0; y < y1; ++y) {
        for (int32_t x = x0; x < x1; ++x) dot(c, x, y, reverse);
    }
}

/* A line of this style along the lower edge y1 of the letters. */
static void draw_line(const canvas_t *c, uint32_t style, int32_t x0, int32_t x1, int32_t y1, int32_t px)
{
    const int32_t thick = px >= 40 ? 3 : 2, y = y1 - thick;
    if (style == CART_READER_WAVE) {
        const int32_t high = thick + 1, step = high * 2; /* up and down again in two steps */
        for (int32_t x = x0; x < x1; ++x) {
            const int32_t at = x % step, up = at < high ? at : step - at;
            rect(c, x, y - up, x + 1, y - up + thick, false);
        }
        return;
    }
    const int32_t on = px / 4 + 2, off = px / 8 + 2;
    for (int32_t x = x0; x < x1;) {
        const int32_t at = style == CART_READER_DASHES ? x % (on + off) : 0;
        const int32_t left = style == CART_READER_DASHES ? (at < on ? on - at : 0) : x1 - x;
        if (left != 0) rect(c, x, y, x + left < x1 ? x + left : x1, y1, false);
        x += left != 0 ? left : on + off - at;
    }
}

/* ---- Marks ---- */

typedef struct {
    const rdr_doc_t *d;
    const canvas_t  *c;
    const rd_item_t *line;
    uint32_t         chapter;
    uint32_t         from, to; /* of one mark; from == to: whatever is in reverse */
    bool             open;     /* a stretch has begun */
    int32_t          x0, x1;
} walk_t;

static bool live(const rdr_mark_t *k, uint32_t chapter)
{
    return (k->flags & (RDR_MARK_DEAD | RDR_MARK_PLACED)) == RDR_MARK_PLACED && k->chapter == chapter;
}

/* Selected text in a reversed mark is as it was, and so can be told from it. */
static bool is_reversed(const walk_t *w, uint32_t at)
{
    const rdr_marks_t *m = &w->d->marks;
    bool marked = false;
    for (uint32_t i = 0u; i < m->count && !marked; ++i) {
        const rdr_mark_t *k = &m->mark[i];
        marked = k->style == CART_READER_REVERSE && live(k, w->chapter) && at >= k->offset && at - k->offset < k->length;
    }
    const bool selected = w->d->sel.chapter == w->chapter && at >= w->d->sel.from && at < w->d->sel.to;
    return marked != selected;
}

static void end_stretch(walk_t *w)
{
    if (w->open && w->from == w->to) {
        rect(w->c, w->x0, w->line->y, w->x1, w->line->y + w->line->h, true);
    }
    w->open = false;
}

static void on_reverse(uint32_t at, uint32_t len, int16_t x, int16_t y, int16_t advance, void *ctx)
{
    walk_t *w = (walk_t *)ctx;
    (void)len;
    (void)y;
    if (!is_reversed(w, at)) {
        end_stretch(w);
        return;
    }
    if (!w->open) w->x0 = x;
    w->x1 = x + advance;
    w->open = true;
}

static void on_marked(uint32_t at, uint32_t len, int16_t x, int16_t y, int16_t advance, void *ctx)
{
    walk_t *w = (walk_t *)ctx;
    (void)len;
    (void)y;
    if (at < w->from || at >= w->to) return;
    if (!w->open) w->x0 = x;
    w->x1 = x + advance;
    w->open = true;
}

static void walk(const rdr_doc_t *d, const rd_item_t *line,
                 void (*on_text)(uint32_t, uint32_t, int16_t, int16_t, int16_t, void *), void *ctx)
{
    const rd_shape_cb_t cb = {.on_text = on_text};
    (void)rd_shape_line(&d->session.cur.layout, line, &d->font, &cb, ctx, NULL);
}

static bool touches(const rd_item_t *line, uint32_t from, uint32_t to)
{
    return line->kind == (uint8_t)RD_ITEM_TEXT_LINE && from < line->text_offset + line->text_len && to > line->text_offset;
}

static bool any_reverse(const walk_t *w)
{
    const rdr_marks_t *m = &w->d->marks;
    if (w->d->sel.chapter == w->chapter && touches(w->line, w->d->sel.from, w->d->sel.to)) return true;
    for (uint32_t i = 0u; i < m->count; ++i) {
        const rdr_mark_t *k = &m->mark[i];
        if (k->style == CART_READER_REVERSE && live(k, w->chapter) && touches(w->line, k->offset, k->offset + k->length)) {
            return true;
        }
    }
    return false;
}

static void paint_mark(walk_t *w, const rdr_mark_t *k, int32_t px)
{
    w->from = k->offset;
    w->to = k->offset + k->length;
    if (!touches(w->line, w->from, w->to)) return;
    w->open = false;
    walk(w->d, w->line, on_marked, w);
    if (!w->open) return;
    const int32_t low = w->line->y + w->line->h;
    if (k->style != CART_READER_REVERSE) draw_line(w->c, k->style, w->x0, w->x1, low, px);
    if ((k->flags & RDR_MARK_NOTE) == 0u || w->to > w->line->text_offset + w->line->text_len) return;
    const int32_t side = px / 4 + 2; /* a note: a small square behind the end */
    rect(w->c, w->x1 + 1, low - side, w->x1 + 1 + side, low, false);
}

/* A ribbon that hangs over the upper edge, with a notch. */
static void paint_bookmark(const canvas_t *c, const rdr_view_t *v)
{
    const int32_t high = v->style.margin_y * 4 / 5, half = high / 3;
    const int32_t middle = c->width - (v->style.margin_x > half * 2 ? v->style.margin_x / 2 : half + 2);
    for (int32_t i = -half; i <= half; ++i) {
        const int32_t in = half - (i < 0 ? -i : i);
        rect(c, middle + i, 0, middle + i + 1, high - in, false);
    }
}

void rdr_paint(rdr_doc_t *d, rdr_page_t *page)
{
    const rdr_marks_t *m = &d->marks;
    const rd_item_t *items = NULL;
    const uint32_t n = lines_of(d, &items), ch = page->meta.start.chapter;
    const canvas_t c = {.page = page, .width = page->desc.width, .height = page->desc.height};
    page->rev = m->rev;
    page->sel_from = page->sel_to = 0u;
    page->meta.flags &= ~(uint32_t)(CART_READER_PAGE_BOOKMARK | CART_READER_PAGE_MARKS);
    if (!layout_of(d)) return;
    if (d->sel.chapter == ch && d->sel.from <= page->last && d->sel.to > page->from) {
        page->sel_from = d->sel.from;
        page->sel_to = d->sel.to;
    }
    walk_t w = {.d = d, .c = &c, .chapter = ch};
    for (uint32_t i = 0u; i < n; ++i) {
        w.line = &items[i];
        if (!any_reverse(&w)) continue;
        w.from = w.to = 0u;
        w.open = false;
        walk(d, w.line, on_reverse, &w);
        end_stretch(&w);
    }
    for (uint32_t k = 0u; k < m->count; ++k) {
        const rdr_mark_t *mark = &m->mark[k];
        if (!live(mark, ch)) continue;
        if (mark->length == 0u) {
            if (mark->offset >= page->from && mark->offset <= page->last) page->meta.flags |= CART_READER_PAGE_BOOKMARK;
            continue;
        }
        if (mark->offset > page->last || mark->offset + mark->length <= page->from) continue;
        page->meta.flags |= CART_READER_PAGE_MARKS;
        for (uint32_t i = 0u; i < n; ++i) {
            w.line = &items[i];
            paint_mark(&w, mark, page->view.style.font_px);
        }
    }
    if ((page->meta.flags & CART_READER_PAGE_BOOKMARK) != 0u) paint_bookmark(&c, &page->view);
}

/* ---- Under a finger ---- */

typedef struct {
    int32_t   x;
    int32_t   best; /* how far the nearest is, -1 = none yet */
    rdr_hit_t hit;
} seek_t;

static void on_near(uint32_t at, uint32_t len, int16_t x, int16_t y, int16_t advance, void *ctx)
{
    seek_t *s = (seek_t *)ctx;
    (void)y;
    const int32_t end = x + advance;
    const int32_t away = s->x < x ? x - s->x : s->x >= end ? s->x - end + 1 : 0;
    if (len == 0u || (s->best >= 0 && away >= s->best)) return;
    s->best = away;
    s->hit = (rdr_hit_t){.offset = at, .length = len, .exact = away == 0};
}

rdr_hit_t rdr_hit(rdr_doc_t *d, int16_t x, int16_t y)
{
    const rd_item_t *items = NULL, *line = NULL;
    const uint32_t n = lines_of(d, &items);
    int32_t best = 0;
    for (uint32_t i = 0u; i < n; ++i) {
        const rd_item_t *it = &items[i];
        if (it->kind != (uint8_t)RD_ITEM_TEXT_LINE || it->text_len == 0u) continue;
        const int32_t end = it->y + it->h;
        const int32_t away = y < it->y ? it->y - y : y >= end ? y - end + 1 : 0;
        if (line && away >= best) continue;
        line = it;
        best = away;
    }
    seek_t s = {.x = x, .best = -1};
    if (line) walk(d, line, on_near, &s);
    /* The room between two lines belongs to both. */
    if (line && best > d->session.cur.layout.eff_line_gap / 2 + 1) s.hit.exact = false;
    return s.hit;
}

void rdr_extent(rdr_doc_t *d, uint32_t from, uint32_t to, uint16_t *top, uint16_t *bottom)
{
    const rd_item_t *items = NULL;
    const uint32_t n = lines_of(d, &items);
    int32_t low = INT32_MAX, high = 0;
    for (uint32_t i = 0u; i < n; ++i) {
        if (!touches(&items[i], from, to)) continue;
        if (items[i].y < low) low = items[i].y;
        if (items[i].y + items[i].h > high) high = items[i].y + items[i].h;
    }
    *top = (uint16_t)(low == INT32_MAX || low < 0 ? 0 : low);
    *bottom = (uint16_t)high;
}
