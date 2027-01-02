#include "rdr_epub.h"

#include "ikb/ikb_codec.h"

#include <string.h>

#define DEPTH        64u
#define SHEETS       8u
#define NOTE_BYTES   900u
#define NOTE_FILES   4u
#define LONG_PARA    (32u * 1024u) /* then a line break ends it */
#define SMALL_IMAGE  6000u         /* bytes: next to text this is a sign, not a picture */
#define IMAGE_BYTES  (4u * 1024u * 1024u)

typedef struct {
    uint32_t text;  /* offset */
    uint64_t file;  /* of the note */
    uint32_t id;
    uint32_t entry;
    uint32_t at;    /* in pool */
    uint16_t len;
} note_t;

typedef struct {
    uint32_t entry; /* RDR_NONE = nothing that could be shown */
    uint32_t text;
    uint32_t alt;
    uint16_t alt_len;
    bool     in_line;
} image_t;

typedef struct {
    ikb_span_t *item;
    uint32_t    count, cap;
} spans_t;

typedef struct {
    const uint8_t *data;
    uint32_t       len; /* padded to 4 when read */
} piece_t;

/* A chapter as the bytes of an .ikc that exists only in pieces. */
struct rdr_chapter {
    const rdr_zip_t *zip;
    char            *text;
    uint32_t         text_len, text_cap;
    char            *pool;
    uint32_t         pool_len, pool_cap;
    uint8_t         *spans, *notes, *images; /* tables */
    image_t         *image;
    uint32_t         image_count;
    uint32_t         meta, total;
    rdr_stream_t    *stream; /* of the picture being read */
    uint32_t         stream_at; /* where it goes on, in the chapter */
    bool             torn;   /* the rest of it cannot be read */
    piece_t          piece[5];
    uint8_t          head[IKC_HEADER_SIZE];
};

typedef struct {
    char     name[12];
    uint8_t  styles; /* bit per inline kind */
    uint8_t  align;
    uint8_t  heading;
    bool     block, quote, pre, skip, list, numbered;
    bool     notes; /* a page of notes: links in them lead back */
    uint16_t items;
} frame_t;

typedef struct {
    const rdr_html_cfg_t *cfg;
    rdr_chapter_t        *out;
    ikb_err_t             err;
    spans_t               span;
    note_t               *note;
    uint32_t              note_count, note_cap;
    uint32_t              image_cap;
    uint32_t              sheet[SHEETS], sheets;
    uint32_t              toc_from, toc_to; /* entries into this file are between */
    frame_t               stack[DEPTH];
    uint32_t              depth;   /* may exceed DEPTH; the rest is not remembered */
    /* What the stack says at its top. */
    uint8_t               styles, align, heading;
    uint32_t              quotes;
    bool                  pre, skip, notes;
    /* The paragraph. */
    bool                  open;
    bool                  live;    /* belongs to this part */
    bool                  done;    /* the next part has begun */
    bool                  gap;     /* a space if more text follows */
    bool                  hollow;  /* nothing but blanks so far */
    bool                  blank;   /* an empty line before the next one */
    bool                  rule;    /* a line across before the next one */
    uint8_t               breaks;
    uint8_t               para_align, para_heading;
    uint32_t              para_quotes;
    bool                  para_pre;
    char                  marker[12]; /* of a list item, due */
    uint32_t              para;    /* start */
    uint32_t              before, spans_before; /* to go back to if nothing comes of it */
    uint32_t              last;    /* character */
    uint8_t               styled;  /* open spans */
    uint32_t              since[7];
    char                  dir[RDR_PATH_MAX]; /* path of the file */
    char                  value[RDR_PATH_MAX];
    char                  classes[128];
    rdr_xml_t             xml;
} html_t;

enum { BOLD = 1, ITALIC = 2, UNDERLINE = 4, STRIKE = 8, CODE = 16, SUP = 32, SUB = 64 };

static const uint8_t kinds[7] = {
    IKB_SPAN_BOLD, IKB_SPAN_ITALIC, IKB_SPAN_UNDERLINE, IKB_SPAN_STRIKE, IKB_SPAN_INLINE_CODE, IKB_SPAN_SUP, IKB_SPAN_SUB
};

static bool is(const char *name, const char *list) /* separated by single spaces */
{
    return rdr_word_in(list, name);
}

#define BLOCKS "p div h1 h2 h3 h4 h5 h6 blockquote pre li ul ol dl dt dd table tr section article aside header " \
               "footer nav figure figcaption body center address main caption details summary form hr"
#define VOIDS  "br hr img image meta link input col area base embed param source track wbr"

/* ---- Output ---- */

static bool grow_bytes(html_t *h, char **buf, uint32_t *cap, uint32_t need)
{
    while (need >= *cap) {
        if (!rdr_grow(&h->cfg->zip->alloc, (void **)buf, 1u, *cap, cap)) {
            h->err = IKB_ERR_NOMEM;
            return false;
        }
    }
    return true;
}

static void emit(html_t *h, const char *s, size_t n)
{
    rdr_chapter_t *c = h->out;
    if (!h->live || h->err != IKB_OK || !grow_bytes(h, &c->text, &c->text_cap, c->text_len + (uint32_t)n)) return;
    memcpy(c->text + c->text_len, s, n);
    c->text_len += (uint32_t)n;
}

static void emit_char(html_t *h, uint32_t cp)
{
    char utf8[4];
    emit(h, utf8, rdr_utf8_put(cp, utf8));
}

static void add_span(html_t *h, uint32_t from, uint32_t to, uint8_t kind, uint8_t arg)
{
    if (!h->live || h->err != IKB_OK || (to <= from && kind != IKB_SPAN_HR)) return;
    if (!rdr_grow(&h->cfg->zip->alloc, (void **)&h->span.item, sizeof(ikb_span_t), h->span.count, &h->span.cap)) {
        h->err = IKB_ERR_NOMEM;
        return;
    }
    h->span.item[h->span.count++] =
        (ikb_span_t){.text_offset = from, .length = to - from, .kind = kind, .arg = arg};
}

/* ---- Paragraphs ---- */

static void set_styles(html_t *h, uint8_t want)
{
    const uint32_t now = h->out->text_len;
    for (uint32_t i = 0u; i < 7u; ++i) {
        const uint8_t bit = (uint8_t)(1u << i);
        if ((h->styled & bit) != 0u && (want & bit) == 0u) add_span(h, h->since[i], now, kinds[i], 0u);
        if ((h->styled & bit) == 0u && (want & bit) != 0u) h->since[i] = now;
    }
    h->styled = want;
}

static void begin(html_t *h)
{
    const rdr_html_cfg_t *cfg = h->cfg;
    uint32_t part = h->xml.offset / RDR_PART_BYTES;
    if (part >= cfg->parts) part = cfg->parts - 1u;
    h->live = part == cfg->part;
    h->done = part > cfg->part;
    h->open = true;
    h->blank |= h->hollow;
    h->hollow = h->gap = false;
    h->breaks = 0u;
    h->last = 0u;
    h->styled = 0u;
    h->para_align = h->align;
    h->para_heading = h->heading;
    h->para_quotes = h->quotes;
    h->para_pre = h->pre;
    h->before = h->out->text_len;
    h->spans_before = h->span.count;
    if (h->live && h->out->text_len != 0u) {
        emit(h, "\n", 1u);
        if (h->rule) add_span(h, h->out->text_len, h->out->text_len, IKB_SPAN_HR, 0u);
        if (h->rule || h->blank) emit(h, "\n", 1u);
    }
    h->blank = h->rule = false;
    h->para = h->out->text_len;
    if (h->marker[0] != '\0') emit(h, h->marker, strlen(h->marker));
    h->marker[0] = '\0';
}

static void finish(html_t *h, bool picture)
{
    if (!h->open) {
        h->blank |= h->hollow;
        h->hollow = false;
        return;
    }
    set_styles(h, 0u);
    const uint32_t end = h->out->text_len;
    if (end == h->para && end != h->before) { /* only a note: text never ends with an empty line */
        h->out->text_len = h->before;
        h->span.count = h->spans_before;
        for (uint32_t i = h->note_count; i > 0u && h->note[i - 1u].text > h->before; --i) h->note[i - 1u].text = h->before;
    }
    if (h->para_align != IKB_ALIGN_DEFAULT) add_span(h, h->para, end, IKB_SPAN_ALIGN, h->para_align);
    if (h->para_pre && !picture) add_span(h, h->para, end, IKB_SPAN_CODE_BLOCK, 0u);
    else if (h->para_heading != 0u && !picture) add_span(h, h->para, end, IKB_SPAN_HEADING, h->para_heading);
    for (uint32_t q = 1u; q <= h->para_quotes && q <= 8u; ++q) add_span(h, h->para, end, IKB_SPAN_QUOTE, (uint8_t)q);
    h->open = h->gap = false;
    h->breaks = 0u;
}

/* What is waiting before more of the paragraph. */
static void settle(html_t *h, uint32_t next)
{
    if (!h->open) begin(h);
    if (h->breaks != 0u) {
        set_styles(h, 0u);
        for (uint32_t i = 0u; i < h->breaks && i < 2u; ++i) emit_char(h, 0x2028u);
    } else if (h->gap && h->last != 0u && !(h->last >= 0x2E80u && next >= 0x2E80u)) {
        emit(h, " ", 1u); /* between ideographs a line end of the file means nothing */
    }
    h->breaks = 0u;
    h->gap = false;
    set_styles(h, h->styles);
}

static void line_break(html_t *h)
{
    if (!h->open) {
        h->hollow = true;
    } else if (h->pre || h->out->text_len - h->para > LONG_PARA) {
        finish(h, false);
    } else if (h->breaks < 2u) {
        ++h->breaks;
    }
}

static bool shown(uint32_t cp)
{
    return cp >= 0x20u && !(cp >= 0x7Fu && cp <= 0x9Fu) && cp != 0xFEFFu && cp != 0x200Bu && cp != 0x2060u &&
           cp != 0xFFFCu && cp != 0xFFFDu;
}

static void put_char(html_t *h, uint32_t cp)
{
    const bool white = cp == ' ' || cp == '\n' || cp == '\t' || cp == '\r' || cp == '\f';
    if (h->pre) {
        if (cp == '\n') {
            if (h->open) finish(h, false);
            else h->hollow = true;
            return;
        }
        if (!shown(cp) && cp != '\t') return;
    } else {
        if (white) {
            h->gap = h->open;
            return;
        }
        if (cp == 0x2028u || cp == 0x2029u) {
            line_break(h);
            return;
        }
        if (!shown(cp)) return;
        /* Indents made of spaces: the layout has its own. */
        if (!h->open && (cp == 0xA0u || cp == 0x3000u || cp == 0x2003u || cp == 0x2002u)) {
            h->hollow = true;
            return;
        }
        if (!h->open) h->hollow = false; /* that was the indent */
    }
    settle(h, cp);
    emit_char(h, cp);
    h->last = cp;
}

static void put_text(html_t *h, const char *s, size_t len, bool raw)
{
    if (h->skip) return;
    for (size_t i = 0u; i < len && h->err == IKB_OK && !h->done;) {
        const uint32_t cp = rdr_xml_char(s, len, &i, raw);
        if (cp != 0u) put_char(h, cp);
    }
}

/* ---- Notes and pictures ---- */

static uint32_t pool_add(html_t *h, const char *s, size_t n)
{
    rdr_chapter_t *c = h->out;
    const uint32_t at = c->pool_len;
    if (n == 0u || !grow_bytes(h, &c->pool, &c->pool_cap, at + (uint32_t)n)) return 0u;
    memcpy(c->pool + at, s, n);
    c->pool_len += (uint32_t)n;
    return at;
}

/* One line of valid text; returns its length. */
static size_t tidy(char *s)
{
    size_t n = 0u;
    const size_t len = strlen(s);
    bool gap = false;
    for (size_t i = 0u; i < len;) {
        const uint32_t cp = rdr_xml_char(s, len, &i, true);
        if (cp == ' ' || cp == '\n' || cp == '\t' || cp == '\r') {
            gap = n != 0u;
        } else if (cp != 0u && shown(cp)) {
            if (gap) s[n++] = ' ';
            gap = false;
            char utf8[4];
            const size_t k = rdr_utf8_put(cp, utf8);
            memcpy(s + n, utf8, k);
            n += k;
        }
    }
    return n;
}

static note_t *add_note(html_t *h)
{
    if (!h->open) begin(h);
    if (!h->live || h->note_count == UINT16_MAX) return NULL;
    if (!rdr_grow(&h->cfg->zip->alloc, (void **)&h->note, sizeof(note_t), h->note_count, &h->note_cap)) {
        h->err = IKB_ERR_NOMEM;
        return NULL;
    }
    note_t *n = &h->note[h->note_count++];
    *n = (note_t){.text = h->out->text_len, .entry = RDR_NONE};
    return n;
}

/* A link to a note stands for the note; its own label is left out. */
static bool note_link(html_t *h)
{
    (void)rdr_xml_attr(&h->xml, "epub:type", h->value, sizeof(h->value));
    if (!rdr_word_in(h->value, "noteref") && !rdr_word_in(h->classes, "duokan-footnote") &&
        !rdr_word_in(h->classes, "noteref")) {
        return false;
    }
    uint32_t id = 0u;
    if (!rdr_xml_attr(&h->xml, "href", h->value, sizeof(h->value))) return false;
    const uint32_t entry = rdr_zip_find(h->cfg->zip, rdr_path_hash(h->dir, h->value, &id));
    if (entry == RDR_NONE || id == 0u) return false;
    note_t *n = add_note(h);
    if (n) {
        n->entry = entry;
        n->id = id;
    }
    return true;
}

static void picture(html_t *h)
{
    rdr_xml_t *x = &h->xml;
    if (h->skip) return;
    (void)rdr_xml_attr(x, "class", h->classes, sizeof(h->classes));
    if (strstr(h->classes, "footnote") || strstr(h->classes, "zhangyue")) {
        if (!rdr_xml_attr(x, "zy-footnote", h->value, sizeof(h->value))) {
            (void)rdr_xml_attr(x, "alt", h->value, sizeof(h->value));
        }
        const size_t n = tidy(h->value);
        note_t *note = n != 0u ? add_note(h) : NULL;
        if (note) {
            note->at = pool_add(h, h->value, n);
            note->len = (uint16_t)n;
        }
        return;
    }
    if (!rdr_xml_attr(x, "src", h->value, sizeof(h->value)) && !rdr_xml_attr(x, "href", h->value, sizeof(h->value))) return;
    const uint32_t entry = rdr_zip_find(h->cfg->zip, rdr_path_hash(h->dir, h->value, NULL));
    const bool small = entry != RDR_NONE && h->cfg->zip->entry[entry].size <= SMALL_IMAGE;
    const bool in_line = small && !h->pre && (h->open || h->heading != 0u);
    if (!in_line) {
        finish(h, false);
        begin(h);
        set_styles(h, 0u);
    } else {
        settle(h, 0u);
    }
    rdr_chapter_t *c = h->out;
    if (h->live && c->image_count < UINT16_MAX && h->err == IKB_OK) {
        if (!rdr_grow(&h->cfg->zip->alloc, (void **)&c->image, sizeof(image_t), c->image_count, &h->image_cap)) {
            h->err = IKB_ERR_NOMEM;
            return;
        }
        image_t *i = &c->image[c->image_count++];
        *i = (image_t){.entry = entry, .in_line = in_line};
        (void)rdr_xml_attr(x, "alt", h->value, 200u);
        const size_t n = tidy(h->value);
        i->alt = pool_add(h, h->value, n);
        i->alt_len = (uint16_t)n;
        if (!in_line && c->text_len != h->para) { /* a list marker stands here */
            c->text_len = h->para;
        }
        i->text = c->text_len;
        emit(h, "\xEF\xBF\xBC", 3u);
    }
    h->last = 0xFFFCu;
    if (!in_line) finish(h, true);
}

/* ---- Tags ---- */

static void top(html_t *h)
{
    h->styles = h->align = h->heading = 0u;
    h->quotes = 0u;
    h->pre = h->skip = h->notes = false;
    for (uint32_t i = 0u; i < h->depth && i < DEPTH; ++i) {
        const frame_t *f = &h->stack[i];
        h->styles |= f->styles;
        if ((f->styles & 0x80u) != 0u) h->styles &= (uint8_t)~(uint32_t)BOLD;
        if (f->align != 0u) h->align = f->align == 0xFFu ? 0u : f->align;
        if (f->heading != 0u) h->heading = f->heading;
        if (f->quote) ++h->quotes;
        h->pre |= f->pre;
        h->skip |= f->skip;
        h->notes |= f->notes;
    }
    h->styles &= 0x7Fu;
}

static void pop_to(html_t *h, uint32_t depth)
{
    bool block = false;
    for (uint32_t i = depth; i < h->depth && i < DEPTH; ++i) block |= h->stack[i].block;
    if (block && !h->skip) finish(h, false);
    h->depth = depth;
    top(h);
}

static void look_at(html_t *h, frame_t *f)
{
    rdr_xml_t *x = &h->xml;
    rdr_look_t look = {0};
    rdr_css_look(h->cfg->css, h->sheet, h->sheets, x->name, h->classes, &look);
    if (rdr_xml_attr(x, "align", h->value, sizeof(h->value))) {
        look.set |= RDR_CSS_ALIGN;
        look.align = strcmp(h->value, "center") == 0 ? IKB_ALIGN_CENTER
                   : strcmp(h->value, "right") == 0 ? IKB_ALIGN_RIGHT : IKB_ALIGN_DEFAULT;
    }
    if (rdr_xml_attr(x, "style", h->value, sizeof(h->value))) rdr_css_inline(h->value, strlen(h->value), &look);
    if ((look.set & RDR_CSS_ALIGN) != 0u) f->align = look.align != 0u && look.align != IKB_ALIGN_LEFT ? look.align : 0xFFu;
    if ((look.set & RDR_CSS_BOLD) != 0u && f->heading == 0u) f->styles |= (look.on & RDR_CSS_BOLD) != 0u ? BOLD : 0x80u;
    if ((look.on & RDR_CSS_ITALIC) != 0u) f->styles |= ITALIC;
    if ((look.on & RDR_CSS_HIDDEN) != 0u) f->skip = true;
    if ((look.on & RDR_CSS_PLAIN_LIST) != 0u) f->list = false;
}

static uint8_t style_of(const char *n)
{
    return is(n, "b strong") ? BOLD : is(n, "i em cite dfn var") ? ITALIC : is(n, "u ins") ? UNDERLINE
         : is(n, "s del strike") ? STRIKE : is(n, "code tt kbd samp") ? CODE
         : strcmp(n, "sup") == 0 ? SUP : strcmp(n, "sub") == 0 ? SUB : 0u;
}

static void link_sheet(html_t *h)
{
    if (!rdr_xml_attr(&h->xml, "href", h->value, sizeof(h->value)) || h->sheets == SHEETS) return;
    const uint32_t entry = rdr_zip_find(h->cfg->zip, rdr_path_hash(h->dir, h->value, NULL));
    if (entry != RDR_NONE) h->sheet[h->sheets++] = entry;
}

/* Something the contents lead to. */
static void look_for_id(html_t *h)
{
    const rdr_html_cfg_t *cfg = h->cfg;
    if (h->toc_from >= h->toc_to) return;
    if (!rdr_xml_attr(&h->xml, "id", h->value, sizeof(h->value)) &&
        !(strcmp(h->xml.name, "a") == 0 && rdr_xml_attr(&h->xml, "name", h->value, sizeof(h->value)))) {
        return;
    }
    uint32_t part = h->xml.offset / RDR_PART_BYTES;
    if (part >= cfg->parts) part = cfg->parts - 1u;
    if (part != cfg->part) return;
    const uint32_t id = (uint32_t)rdr_hash(0u, h->value, strlen(h->value));
    /* Before the text that comes next, which will begin a line of its own. */
    const uint32_t len = h->out->text_len;
    const uint32_t at = h->open ? len : len + (len != 0u ? 1u : 0u) + (len != 0u && (h->blank || h->hollow || h->rule) ? 1u : 0u);
    for (uint32_t i = h->toc_from; i < h->toc_to; ++i) {
        if (cfg->toc[i].id == id && cfg->toc[i].chapter == cfg->uid - part && cfg->place[i].chapter == RDR_NONE) {
            cfg->place[i] = (rdr_place_t){cfg->uid, at};
        }
    }
}

/* Nothing leads past the end of the text, and an id may come after it. */
static void settle_places(const html_t *h)
{
    for (uint32_t i = h->toc_from; i < h->toc_to; ++i) {
        rdr_place_t *p = &h->cfg->place[i];
        if (p->chapter == h->cfg->uid && p->offset > h->out->text_len) p->offset = h->out->text_len;
    }
}

static void open_tag(html_t *h)
{
    rdr_xml_t *x = &h->xml;
    const char *n = x->name;
    if (!x->empty && is(n, "script style")) {
        rdr_xml_skip_raw(x);
        return;
    }
    (void)rdr_xml_attr(x, "class", h->classes, sizeof(h->classes));
    const bool block = is(n, BLOCKS);
    if (block && !h->skip) finish(h, false);
    look_for_id(h);
    if (strcmp(n, "link") == 0) link_sheet(h);
    else if (is(n, "img image")) picture(h);
    else if (strcmp(n, "br") == 0 && !h->skip) line_break(h);
    else if (strcmp(n, "hr") == 0 && !h->skip) h->rule = true;
    if (is(n, VOIDS) || x->empty) return;

    /* Tags that are often left open. */
    if (h->depth != 0u && h->depth <= DEPTH) {
        const char *over = h->stack[h->depth - 1u].name;
        if ((strcmp(over, "p") == 0 && block) || (is(n, "li td th tr dt dd") && strcmp(over, n) == 0)) {
            pop_to(h, h->depth - 1u);
        }
    }
    if (h->depth >= DEPTH) {
        ++h->depth;
        return;
    }
    frame_t *up = h->depth != 0u ? &h->stack[h->depth - 1u] : NULL;
    frame_t *f = &h->stack[h->depth++];
    *f = (frame_t){.block = block, .styles = style_of(n)};
    const size_t len = strlen(n);
    memcpy(f->name, n, len < sizeof(f->name) ? len : sizeof(f->name) - 1u);
    if (n[0] == 'h' && n[1] >= '1' && n[1] <= '6' && n[2] == '\0') f->heading = (uint8_t)(n[1] - '0');
    f->quote = strcmp(n, "blockquote") == 0;
    f->pre = strcmp(n, "pre") == 0;
    f->numbered = strcmp(n, "ol") == 0;
    f->list = f->numbered || strcmp(n, "ul") == 0;
    if (strcmp(n, "center") == 0) f->align = IKB_ALIGN_CENTER;
    f->skip = is(n, "head title noscript template") || rdr_xml_attr(x, "hidden", h->value, sizeof(h->value));
    look_at(h, f);
    if (is(n, "td th") && h->open) h->gap = true;
    if (!h->skip && !f->skip) {
        if (strcmp(n, "a") == 0) {
            f->skip = !h->notes && note_link(h);
        } else if (block) {
            /* Notes are shown where they are mentioned. */
            (void)rdr_xml_attr(x, "epub:type", h->value, sizeof(h->value));
            f->skip = rdr_word_in(h->value, "footnote") || rdr_word_in(h->value, "footnotes") ||
                      rdr_word_in(h->classes, "duokan-footnote-content");
            if (strcmp(n, "nav") == 0 && h->value[0] != '\0' && !rdr_word_in(h->value, "toc")) f->skip = true;
            f->notes = strstr(h->value, "rearnote") != NULL || strstr(h->value, "endnote") != NULL;
        }
        if (strcmp(n, "li") == 0 && up && up->list && !f->skip) {
            char *m = h->marker;
            uint32_t v = ++up->items;
            if (!up->numbered) {
                memcpy(m, "\xE2\x80\xA2 ", 5u); /* a bullet */
            } else {
                char digit[6];
                uint32_t k = 0u;
                do digit[k++] = (char)('0' + v % 10u);
                while ((v /= 10u) != 0u && k < sizeof(digit));
                while (k != 0u) *m++ = digit[--k];
                memcpy(m, ". ", 3u);
            }
        }
    }
    top(h);
}

static void close_tag(html_t *h)
{
    const char *n = h->xml.name;
    if (h->depth > DEPTH) {
        --h->depth;
        return;
    }
    uint32_t i = h->depth;
    while (i > 0u && strncmp(h->stack[i - 1u].name, n, sizeof(h->stack[0].name) - 1u) != 0) --i;
    if (i != 0u) pop_to(h, i - 1u);
    else if (is(n, BLOCKS) && !is(n, VOIDS) && !h->skip) finish(h, false);
}

/* ---- Notes from where they are kept ---- */

typedef struct {
    uint32_t id;    /* of the note being read, 0 = none */
    uint32_t until; /* it ends when fewer tags are open */
    uint32_t link;  /* depth of a link at its very start, which leads back */
    bool     within; /* the id is on something inside the line, not around the note */
    size_t   len;
    char     text[NOTE_BYTES];
} keep_t;

static bool wanted(const html_t *h, uint32_t entry, uint32_t id)
{
    for (uint32_t i = 0u; i < h->note_count; ++i) {
        if (h->note[i].entry == entry && h->note[i].id == id && h->note[i].len == 0u) return true;
    }
    return false;
}

static void keep(html_t *h, uint32_t entry, keep_t *k)
{
    k->text[k->len] = '\0';
    const size_t len = tidy(k->text);
    const uint32_t at = pool_add(h, k->text, len);
    for (uint32_t i = 0u; i < h->note_count; ++i) {
        note_t *n = &h->note[i];
        if (n->entry != entry || n->id != k->id || n->len != 0u) continue;
        n->at = at;
        n->len = (uint16_t)len;
    }
    k->id = 0u;
}

static void keep_text(keep_t *k, const rdr_xml_t *x)
{
    for (size_t i = 0u; i < x->len;) {
        const uint32_t cp = rdr_xml_char(x->text, x->len, &i, x->raw);
        char utf8[4];
        const size_t n = cp != 0u ? rdr_utf8_put(cp, utf8) : 0u;
        if (k->len + n >= sizeof(k->text)) return;
        if (k->len == 0u && (cp == ' ' || cp == '\n' || cp == '\r' || cp == '\t')) continue;
        memcpy(k->text + k->len, utf8, n);
        k->len += n;
    }
}

static void read_notes(html_t *h, uint32_t entry, keep_t *k)
{
    rdr_xml_t *x = &h->xml;
    h->err = rdr_xml_open(x, h->cfg->zip, entry);
    uint32_t depth = 0u;
    rdr_tok_t t;
    k->id = 0u;
    while (h->err == IKB_OK && (t = rdr_xml_next(x)) != RDR_TOK_END) {
        if (t == RDR_TOK_TEXT) {
            if (k->id != 0u && k->link == 0u) keep_text(k, x);
            continue;
        }
        const bool lone = is(x->name, VOIDS) || x->empty, block = is(x->name, BLOCKS);
        if (k->id != 0u && block && k->len != 0u && k->len + 1u < sizeof(k->text)) k->text[k->len++] = ' ';
        if (t == RDR_TOK_OPEN) {
            if (rdr_xml_attr(x, "id", h->value, sizeof(h->value))) {
                const uint32_t id = (uint32_t)rdr_hash(0u, h->value, strlen(h->value));
                if (wanted(h, entry, id)) {
                    if (k->id != 0u) keep(h, entry, k);
                    k->id = id;
                    k->len = 0u;
                    k->link = 0u;
                    k->within = !block;
                    k->until = depth + (block ? 1u : 0u);
                }
            }
            if (lone) continue;
            ++depth;
            if (k->id != 0u && k->len == 0u && k->link == 0u && strcmp(x->name, "a") == 0) k->link = depth;
        } else if (!lone) {
            if (depth != 0u) --depth;
            if (k->link > depth) k->link = 0u;
            if (k->id == 0u || depth >= k->until) continue;
            if (k->within && k->len == 0u && depth != 0u) k->until = depth;
            else keep(h, entry, k);
        }
    }
    if (k->id != 0u) keep(h, entry, k);
    if (h->err == IKB_OK) h->err = x->err;
    rdr_xml_close(x);
}

static void fetch_notes(html_t *h)
{
    const ikb_alloc_t *a = &h->cfg->zip->alloc;
    keep_t *k = NULL;
    uint32_t file[NOTE_FILES], files = 0u;
    for (uint32_t i = 0u; i < h->note_count && h->err == IKB_OK; ++i) {
        const uint32_t entry = h->note[i].entry;
        if (entry == RDR_NONE || h->note[i].len != 0u) continue;
        uint32_t f = 0u;
        while (f < files && file[f] != entry) ++f;
        if (f < files || files == NOTE_FILES) continue;
        file[files++] = entry;
        if (!k) k = (keep_t *)a->alloc(a->ctx, sizeof(*k));
        if (!k) h->err = IKB_ERR_NOMEM;
        else read_notes(h, entry, k);
        /* A note that cannot be read is no reason not to show the chapter. */
        if (h->err == IKB_ERR_FORMAT || h->err == IKB_ERR_UNSUPPORTED) h->err = IKB_OK;
    }
    a->free(a->ctx, k);
}

/* ---- The chapter as a file ---- */

static uint32_t align4(uint32_t v) { return (v + 3u) & ~3u; }

static uint8_t *put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    return p + 2;
}
static uint8_t *put32(uint8_t *p, uint32_t v) { return put16(put16(p, v & 0xFFFFu), v >> 16); }

static bool before(const ikb_span_t *a, const ikb_span_t *b)
{
    if (a->text_offset != b->text_offset) return a->text_offset < b->text_offset;
    if (a->length != b->length) return a->length > b->length;
    if (a->kind != b->kind) return a->kind < b->kind;
    return a->arg < b->arg;
}

/* They come nearly in order. */
static void sort_spans(spans_t *s)
{
    for (uint32_t i = 1u; i < s->count; ++i) {
        const ikb_span_t x = s->item[i];
        uint32_t k = i;
        while (k > 0u && before(&x, &s->item[k - 1u])) {
            s->item[k] = s->item[k - 1u];
            --k;
        }
        s->item[k] = x;
    }
}

static uint8_t *table(html_t *h, uint32_t count, uint32_t size)
{
    if (count == 0u || h->err != IKB_OK) return NULL;
    uint8_t *p = (uint8_t *)h->cfg->zip->alloc.alloc(h->cfg->zip->alloc.ctx, (size_t)count * size);
    if (!p) h->err = IKB_ERR_NOMEM;
    return p;
}

/* Reads just far enough to know the size. */
uint8_t rdr_picture_size(rdr_stream_t *s, uint8_t *buf, size_t cap, uint32_t *w, uint32_t *h)
{
    size_t n = 0u;
    if (rdr_stream_read(s, buf, 24u, &n) != IKB_OK || n < 24u) return IKB_PIX_NONE;
    if (memcmp(buf, "\x89PNG\r\n\x1a\n", 8u) == 0) {
        *w = (uint32_t)buf[16] << 24 | (uint32_t)buf[17] << 16 | (uint32_t)buf[18] << 8 | buf[19];
        *h = (uint32_t)buf[20] << 24 | (uint32_t)buf[21] << 16 | (uint32_t)buf[22] << 8 | buf[23];
        return IKB_PIX_PNG;
    }
    if (buf[0] != 0xFFu || buf[1] != 0xD8u) return IKB_PIX_NONE;
    size_t at = 2u, have = 24u;
    for (;;) { /* marker, length, and for a frame: bits, height, width */
        if (have - at < 9u) {
            memmove(buf, buf + at, have - at);
            have -= at;
            at = 0u;
            if (rdr_stream_read(s, buf + have, 32u, &n) != IKB_OK || have + n < 9u) return IKB_PIX_NONE;
            have += n;
        }
        const uint8_t *p = buf + at;
        if (p[0] != 0xFFu) return IKB_PIX_NONE;
        if (p[1] == 0xFFu) { /* padding */
            ++at;
            continue;
        }
        if (p[1] >= 0xC0u && p[1] <= 0xCFu && p[1] != 0xC4u && p[1] != 0xC8u && p[1] != 0xCCu) {
            *h = (uint32_t)p[5] << 8 | p[6];
            *w = (uint32_t)p[7] << 8 | p[8];
            return IKB_PIX_JPEG;
        }
        size_t skip = 2u + ((size_t)p[2] << 8 | p[3]);
        while (skip > have - at) {
            skip -= have - at;
            at = 0u;
            if (rdr_stream_read(s, buf, cap, &have) != IKB_OK || have == 0u) return IKB_PIX_NONE;
        }
        at += skip;
    }
}

static void write_images(html_t *h, bool *missing)
{
    rdr_chapter_t *c = h->out;
    const rdr_zip_t *z = h->cfg->zip;
    uint64_t at = c->meta;
    for (uint32_t i = 0u; i < c->image_count && h->err == IKB_OK; ++i) {
        image_t *im = &c->image[i];
        const rdr_entry_t *e = im->entry != RDR_NONE ? &z->entry[im->entry] : NULL;
        uint32_t w = 0u, high = 0u;
        uint8_t fmt = IKB_PIX_NONE;
        rdr_stream_t *s = NULL;
        if (e && e->size != 0u && e->size <= IMAGE_BYTES) {
            const ikb_err_t err = rdr_stream_open(z, im->entry, &s);
            if (err == IKB_OK) fmt = rdr_picture_size(s, (uint8_t *)h->xml.buf, sizeof(h->xml.buf), &w, &high);
            else if (err == IKB_ERR_NOMEM || err == IKB_ERR_ABORTED) h->err = err;
            rdr_stream_close(s);
        }
        const bool ok = fmt != IKB_PIX_NONE && w != 0u && high != 0u && w <= 16384u && high <= 16384u;
        if (!ok) {
            im->entry = RDR_NONE;
            *missing = true;
        }
        const uint32_t size = ok ? e->size : 0u;
        uint8_t *p = put32(c->images + i * IKC_IMAGE_ENTRY_SIZE, im->text);
        for (uint32_t k = 0u; k < 2u; ++k) p = put16(put16(p, ok ? w : 0u), ok ? high : 0u); /* original, stored */
        p = put16(p, 0u);
        *p++ = ok ? fmt : (uint8_t)IKB_PIX_NONE;
        *p++ = IKB_CODEC_RAW;
        /* A cover or a plate: nothing else in the file. */
        const bool alone = ok && !im->in_line && c->text_len == 3u && h->cfg->parts == 1u && high >= 300u;
        p = put16(p, (im->in_line ? IKB_IMG_FLAG_IS_INLINE : 0u) | (ok ? 0u : IKB_IMG_FLAG_SOURCE_MISSING) |
                     (alone ? IKB_IMG_FLAG_FULL_PAGE : 0u));
        p = put32(put16(p, im->alt_len), im->alt_len != 0u ? im->alt : 0u);
        p = put32(put32(put32(p, ok ? (uint32_t)at : 0u), size), size);
        (void)put32(p, ok ? e->crc : 0u);
        at += align4(size);
        if (at > UINT32_MAX / 2u) h->err = IKB_ERR_LIMIT;
    }
    c->total = (uint32_t)at;
}

static ikb_err_t assemble(html_t *h)
{
    rdr_chapter_t *c = h->out;
    sort_spans(&h->span);
    uint32_t notes = 0u;
    for (uint32_t i = 0u; i < h->note_count; ++i) notes += h->note[i].len != 0u ? 1u : 0u;
    c->spans = table(h, h->span.count, IKC_SPAN_ENTRY_SIZE);
    c->notes = table(h, notes, IKC_FOOTNOTE_ENTRY_SIZE);
    c->images = table(h, c->image_count, IKC_IMAGE_ENTRY_SIZE);
    if (h->err != IKB_OK) return h->err;
    uint8_t *p = c->spans;
    for (uint32_t i = 0u; i < h->span.count; ++i) {
        const ikb_span_t *s = &h->span.item[i];
        p = put32(put32(p, s->text_offset), s->length);
        *p++ = s->kind;
        *p++ = s->arg;
        p = put16(p, 0u);
    }
    p = c->notes;
    for (uint32_t i = 0u; i < h->note_count; ++i) {
        const note_t *n = &h->note[i];
        if (n->len != 0u) p = put16(put16(put32(put32(p, n->text), n->at), n->len), 0u);
    }
    c->piece[0] = (piece_t){c->spans, h->span.count * IKC_SPAN_ENTRY_SIZE};
    c->piece[1] = (piece_t){c->notes, notes * IKC_FOOTNOTE_ENTRY_SIZE};
    c->piece[2] = (piece_t){c->images, c->image_count * IKC_IMAGE_ENTRY_SIZE};
    c->piece[3] = (piece_t){(const uint8_t *)c->pool, c->pool_len};
    c->piece[4] = (piece_t){(const uint8_t *)c->text, c->text_len};
    uint32_t start[6] = {IKC_HEADER_SIZE};
    for (uint32_t i = 0u; i < 5u; ++i) start[i + 1u] = start[i] + align4(c->piece[i].len);
    c->meta = start[5];
    bool missing = false;
    write_images(h, &missing);
    if (h->err != IKB_OK) return h->err;

    static const uint8_t zero[4] = {0u};
    uint32_t crc = 0u;
    for (uint32_t i = 0u; i < 5u; ++i) {
        const piece_t *q = &c->piece[i];
        if (q->len == 0u) continue;
        crc = ikb_crc32_update(crc, q->data, q->len);
        crc = ikb_crc32_update(crc, zero, align4(q->len) - q->len);
    }
    p = c->head;
    memcpy(p, "IKC1", 4u);
    p = put16(p + 4, IKC_VERSION);
    p = put16(p, (c->image_count != 0u ? IKC_FLAG_HAS_IMAGES : 0u) | (notes != 0u ? IKC_FLAG_HAS_FOOTNOTES : 0u) |
                 (h->span.count != 0u ? IKC_FLAG_HAS_SPANS : 0u) | (missing ? IKC_FLAG_HAS_MISSING_IMAGES : 0u));
    p = put32(put32(put32(put32(p, h->cfg->uid), c->total), c->meta), start[4]);
    p = put32(put32(p, c->text_len), c->text_len);
    p = put16(put16(put16(put16(p, IKB_CODEC_RAW), notes), c->image_count), 0u);
    p = put32(put32(put32(p, h->span.count), c->pool_len != 0u ? start[3] : 0u), c->pool_len);
    p = put32(p, 0u); /* UTF-16 length: not counted */
    p = put32(p, ikb_crc32(c->head, IKC_HEADER_CRC_COVER_SIZE));
    (void)put32(p, c->meta != IKC_HEADER_SIZE ? crc : 0u);
    return IKB_OK;
}

static void drop_text(rdr_chapter_t *c)
{
    const ikb_alloc_t *a = &c->zip->alloc;
    a->free(a->ctx, c->text);
    a->free(a->ctx, c->pool);
    a->free(a->ctx, c->spans);
    a->free(a->ctx, c->notes);
    c->text = c->pool = NULL;
    c->spans = c->notes = NULL;
}

static ikb_err_t read_meta(rdr_chapter_t *c, uint32_t at, uint8_t *dst, size_t n)
{
    if (!c->text && c->piece[4].len != 0u) return IKB_ERR_IO; /* read before */
    const bool all = at + n == c->meta;
    uint32_t start = IKC_HEADER_SIZE;
    for (uint32_t i = 0u; i < 5u && n != 0u; ++i) {
        const piece_t *q = &c->piece[i];
        const uint32_t end = start + align4(q->len);
        while (at < end && n != 0u) {
            const uint32_t in = at - start;
            size_t part = in < q->len ? q->len - in : end - at;
            if (part > n) part = n;
            if (in < q->len) memcpy(dst, q->data + in, part);
            else memset(dst, 0, part);
            dst += part;
            at += (uint32_t)part;
            n -= part;
        }
        start = end;
    }
    if (all) drop_text(c); /* whoever reads it has a copy now */
    return IKB_OK;
}

/* The picture at this place, where it starts and ends; padding follows. */
static const image_t *image_at(const rdr_chapter_t *c, uint32_t at, uint32_t *from, uint32_t *to)
{
    uint32_t start = c->meta;
    for (uint32_t i = 0u; i < c->image_count; ++i) {
        if (c->image[i].entry == RDR_NONE) continue;
        const uint32_t size = c->zip->entry[c->image[i].entry].size;
        if (at < start + align4(size)) {
            *from = start;
            *to = start + size;
            return &c->image[i];
        }
        start += align4(size);
    }
    return NULL;
}

static void drop_stream(rdr_chapter_t *c)
{
    rdr_stream_close(c->stream);
    c->stream = NULL;
}

/* A damaged picture becomes one that fails its checksum; the text is fine. */
static ikb_err_t read_image(rdr_chapter_t *c, uint32_t at, uint8_t *dst, size_t n)
{
    uint32_t from = 0u, to = 0u;
    const image_t *im = image_at(c, at, &from, &to);
    if (!im) return IKB_ERR_FORMAT;
    if (at >= to) {
        memset(dst, 0, n);
        return n <= align4(to - from) + from - at ? IKB_OK : IKB_ERR_INVALID_ARG;
    }
    if (n > to - at) return IKB_ERR_INVALID_ARG;
    ikb_err_t err = IKB_OK;
    if (at == from) {
        drop_stream(c);
        c->torn = false;
        err = rdr_stream_open(c->zip, im->entry, &c->stream);
    } else if (at != c->stream_at || (!c->stream && !c->torn)) {
        return IKB_ERR_INVALID_ARG; /* from front to back */
    }
    size_t got = 0u;
    if (err == IKB_OK && !c->torn) err = rdr_stream_read(c->stream, dst, n, &got);
    if (err != IKB_OK && err != IKB_ERR_FORMAT && err != IKB_ERR_UNSUPPORTED) return err;
    if (got < n) {
        memset(dst + got, 0, n - got);
        c->torn = true;
    }
    c->stream_at = at + (uint32_t)n;
    if (c->stream_at == to) drop_stream(c);
    return IKB_OK;
}

uint32_t rdr_html_piece(const rdr_chapter_t *c, uint32_t at, uint32_t max)
{
    uint32_t from = 0u, to = c->total;
    if (at < IKC_HEADER_SIZE) to = IKC_HEADER_SIZE;
    else if (at < c->meta) to = c->meta;
    else if (image_at(c, at, &from, &to) && at >= to) to = from + align4(to - from);
    return to - at < max ? to - at : max;
}

static ikb_err_t chapter_read(void *ctx, uint64_t at, void *buf, size_t n)
{
    rdr_chapter_t *c = (rdr_chapter_t *)ctx;
    if (at > c->total || n > c->total - at) return IKB_ERR_FORMAT;
    if (n == 0u) return IKB_OK;
    if (at + n <= IKC_HEADER_SIZE) {
        memcpy(buf, c->head + at, n);
        return IKB_OK;
    }
    if (at >= c->meta) return read_image(c, (uint32_t)at, (uint8_t *)buf, n);
    return at >= IKC_HEADER_SIZE && at + n <= c->meta ? read_meta(c, (uint32_t)at, (uint8_t *)buf, n) : IKB_ERR_INVALID_ARG;
}

static ikb_err_t chapter_size(void *ctx, uint64_t *out)
{
    *out = ((const rdr_chapter_t *)ctx)->total;
    return IKB_OK;
}

/* ---- */

static void read_all(html_t *h)
{
    rdr_xml_t *x = &h->xml;
    h->err = rdr_xml_open(x, h->cfg->zip, h->cfg->entry);
    rdr_tok_t t;
    while (h->err == IKB_OK && !h->done && (t = rdr_xml_next(x)) != RDR_TOK_END) {
        if (t == RDR_TOK_TEXT) put_text(h, x->text, x->len, x->raw);
        else if (t == RDR_TOK_OPEN) open_tag(h);
        else close_tag(h);
    }
    if (h->err == IKB_OK) h->err = x->err;
    h->skip = false;
    finish(h, false);
    rdr_xml_close(x);
    if (h->err == IKB_ERR_FORMAT && h->out->text_len != 0u) h->err = IKB_OK; /* show what there is */
}

static ikb_err_t start(const rdr_html_cfg_t *cfg, html_t **out)
{
    const ikb_alloc_t *a = &cfg->zip->alloc;
    html_t *h = (html_t *)a->alloc(a->ctx, sizeof(*h));
    rdr_chapter_t *c = (rdr_chapter_t *)a->alloc(a->ctx, sizeof(*c));
    if (!h || !c) {
        a->free(a->ctx, h);
        a->free(a->ctx, c);
        return IKB_ERR_NOMEM;
    }
    memset(h, 0, offsetof(html_t, xml));
    memset(c, 0, sizeof(*c));
    c->zip = cfg->zip;
    h->cfg = cfg;
    h->out = c;
    h->toc_from = cfg->toc_count;
    for (uint32_t i = 0u; i < cfg->toc_count; ++i) {
        if (cfg->toc[i].chapter != cfg->uid - cfg->part || cfg->toc[i].id == 0u) continue;
        if (h->toc_from > i) h->toc_from = i;
        h->toc_to = i + 1u;
    }
    const ikb_err_t err = rdr_zip_name(cfg->zip, cfg->entry, h->dir);
    if (err != IKB_OK) h->dir[0] = '\0';
    *out = h;
    return IKB_OK;
}

static void stop(html_t *h)
{
    const ikb_alloc_t *a = &h->cfg->zip->alloc;
    a->free(a->ctx, h->span.item);
    a->free(a->ctx, h->note);
    a->free(a->ctx, h);
}

ikb_err_t rdr_html_open(const rdr_html_cfg_t *cfg, rdr_chapter_t **out, ikc_reader_t *reader)
{
    html_t *h = NULL;
    ikb_err_t err = start(cfg, &h);
    if (err != IKB_OK) return err;
    rdr_chapter_t *c = h->out;
    read_all(h);
    settle_places(h);
    if (h->err == IKB_OK) fetch_notes(h);
    err = h->err == IKB_OK ? assemble(h) : h->err;
    stop(h);
    if (err == IKB_OK) {
        const ikb_io_t io = {.read_at = chapter_read, .get_size = chapter_size, .ctx = c};
        err = ikc_open_slice(reader, &io, 0u, c->total, NULL);
    }
    if (err != IKB_OK) {
        rdr_html_close(c);
        return err;
    }
    *out = c;
    return IKB_OK;
}

void rdr_html_close(rdr_chapter_t *c)
{
    if (!c) return;
    const ikb_alloc_t *a = &c->zip->alloc;
    drop_stream(c);
    drop_text(c);
    a->free(a->ctx, c->images);
    a->free(a->ctx, c->image);
    a->free(a->ctx, c);
}
