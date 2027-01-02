#ifndef CARTOS_READER_V1_H
#define CARTOS_READER_V1_H

/* reader v1: documents in, page surfaces out. Documents and pages belong to the
 * app that asked for them and disappear with it.
 *
 * A location is chapter:u32 offset:u32. Offsets count UTF-8 bytes of the chapter
 * text, so a saved location survives a change of font or screen. An offset past
 * the end, UINT32_MAX included, means the chapter's last page: prev may say so
 * instead of laying out the previous chapter early. start is always exact.
 *
 * Asynchronous, answered by CART_EV_ASYNC_DONE (handle, payload):
 *   OPEN          source:u16 uri_len:u16 blob:u32 uri
 *                 -> CART_TYPE_READER_DOC, chapters:u32 toc_entries:u32
 *                    FAULT for a damaged file or no book, VERSION for a newer format
 *   LOAD_CHAPTER  doc:u32 chapter:u32
 *                 -> no handle, chapter:u32 length:u32. Optional warm-up, RENDER
 *                    loads what it needs
 *   RENDER        doc:u32 location width:u16 height:u16 format:u8 hint:u8
 *                 reserved:u16                                           20 B
 *                 -> CART_TYPE_SURFACE, page                             28 B
 *                    page: start, prev, next locations, flags:u32
 *   PREFETCH      doc:u32   the page after the last one rendered, same options
 *                 -> no handle, no payload
 *   GET_TOC       doc:u32 offset:u32 limit:u16 reserved:u16
 *                 -> CART_TYPE_BLOB of count entries, next_offset:u32 count:u16
 *                    flags:u16 (bit0 end)
 *                    entry: location level:u16 state:u16 title[64]       76 B
 *   SELECT        doc:u32 how:u16 reserved:u16 x:i16 y:i16              12 B
 *                 in the page last rendered, see cart_reader_select_t
 *                 -> no handle, selection: location length:u32 mark:u32
 *                    style:u16 top:u16 bottom:u16 flags:u16              24 B
 *   MARK          doc:u32 mark:u32 style:u16 note_len:u16 note
 *                 mark 0 makes one of the selection, which ends with that.
 *                 CART_READER_KEEP leaves the style or the note as it is
 *                 -> no handle, mark:u32
 *   UNMARK        doc:u32 mark:u32 -> nothing
 *   BOOKMARK      doc:u32 on:u32   for the page last rendered -> nothing
 *   GET_MARKS     as GET_TOC, in the order of the book
 *                 -> CART_TYPE_BLOB of count entries, next_offset:u32 count:u16
 *                    flags:u16 total:u32
 *                    entry: location length:u32 mark:u32 style:u16 flags:u16
 *                           text[96] note[96]                           212 B
 *   GET_NOTE      doc:u32 mark:u32 -> CART_TYPE_BLOB with the whole note, which
 *                 may be longer than MARK takes; no handle if there is none
 *   LOOKUP        doc:u32 location length:u32 index:u16 0:u16   text of the book:
 *                 a word, or some                                         20 B
 *                 -> CART_TYPE_BLOB with the names of the entries that may be
 *                    meant, a line each: the word, its base, phrases it is part of;
 *                    then of one of them how it is written, how it sounds, what it
 *                    means and a definition in its own language, one behind the
 *                    other; state:u16 index:u16 count:u16 and five lengths:u16 16 B
 *                 index is the entry wanted, CART_READER_KEEP the one that suits
 *                 best. No handle if nothing was found. NOT_FOUND without a
 *                 dictionary
 *   MARK_WORD     as LOOKUP, with the index it gave and state:u16 -> nothing
 * Synchronous:
 *   SET_STYLE     doc:u32 font_px:u16 line_percent:u16 margin_x:u16 margin_y:u16
 *                 justify:u8 more:u8 vocabulary:u16  used by later RENDER      16 B
 *                 more: bits 0-1 cart_reader_gap_t, bit 2 no indent, bit 3 no pictures
 *                 also by documents opened later; kept over a restart
 *   GET_STYLE     doc:u32 -> as SET_STYLE has it
 *   SET_TAPS      nine cart_reader_tap_t:u8, line by line, 0:u8 three times     12 B
 *                 what a tap on each ninth of a page does, for the application to
 *                 follow. One has to be the menu. Kept over a restart
 *   GET_TAPS      empty -> as SET_TAPS has it. Valid while a document is open
 *   GET_PROGRESS  doc:u32 -> location of the last rendered page, parts:u32
 *   RESOLVE       doc:u32 parts:u32 -> location
 *   GET_STATE     doc:u32 chapter:u32 -> chapters:u32 ready:u32 failed:u32 parts:u32
 *                 state of that chapter:u32                              20 B
 *   GET_PLACE     doc:u32 -> location where this book was left, the beginning if
 *                 that is not known. For RENDER: the offset may only stand for
 *                 the place until then. The service keeps it by itself
 *
 * A book in another format is converted while it is open, chapter by chapter, and
 * the result is kept. RENDER of a chapter that is pending has it converted first;
 * one that failed is shown as a page that says so. parts of GET_STATE tells how far
 * this is; at CART_READER_PARTS nothing more is going to change. CART_EV_SERVICE
 * (no payload, all arguments 0) says that GET_STATE has something new.
 * parts runs from 0 to CART_READER_PARTS over the whole book.
 *
 * Marks are lines below, or the reverse of, some of the text, with or without a
 * note, and bookmarks. The service draws them, and the selection in reverse, with
 * every RENDER; after a change the application asks for the page again. It keeps
 * them in a file for each book and finds them again when the text has changed a
 * little. Numbers of marks hold while the document is open. DENIED where nothing
 * can be kept, VERSION when a later version has written the file. An operation
 * that fails has changed nothing.
 *
 * A name like "weread:695233" is a book of another service, chapters of which may
 * still be missing. RENDER and LOAD_CHAPTER of one of them fail with NOT_FOUND: ask
 * that service for it and try again. What others have marked has fine dots below.
 *
 * With a vocabulary other than 0, less common words of an English book have a
 * short meaning above them. Words that are marked as known have none; unknown ones,
 * and phrases, always have. Words come from a dictionary on the card. */
#include "cart_abi_wire.h"

#define CART_READER_SERVICE "reader"
#define CART_READER_VERSION 1u

enum {
    CART_READER_OP_OPEN = 1, CART_READER_OP_LOAD_CHAPTER = 2, CART_READER_OP_RENDER = 3,
    CART_READER_OP_PREFETCH = 4, CART_READER_OP_GET_TOC = 5,
    CART_READER_OP_SELECT = 6, CART_READER_OP_MARK = 7, CART_READER_OP_UNMARK = 8,
    CART_READER_OP_BOOKMARK = 9, CART_READER_OP_GET_MARKS = 10, CART_READER_OP_GET_NOTE = 11,
    CART_READER_OP_LOOKUP = 12, CART_READER_OP_MARK_WORD = 13, CART_READER_OP_GET_STYLE = 14,
    CART_READER_OP_SET_STYLE = 16, CART_READER_OP_GET_PROGRESS = 17, CART_READER_OP_RESOLVE = 18,
    CART_READER_OP_GET_STATE = 19, CART_READER_OP_GET_PLACE = 20,
    CART_READER_OP_GET_TAPS = 21, CART_READER_OP_SET_TAPS = 22
};

#define CART_READER_URI_MAX       512u
#define CART_READER_TITLE_MAX     64u /* including NUL */
#define CART_READER_PARTS         10000u
#define CART_READER_RENDER_SIZE   20u
#define CART_READER_PAGE_SIZE     28u
#define CART_READER_TOC_REQ_SIZE  12u
#define CART_READER_TOC_HEAD_SIZE 8u
#define CART_READER_TOC_SIZE      76u
#define CART_READER_STYLE_SIZE    16u
#define CART_READER_TAPS          9u
#define CART_READER_TAPS_SIZE     12u
#define CART_READER_STATE_SIZE    20u
#define CART_READER_SELECT_SIZE   12u
#define CART_READER_SELECTION_SIZE 24u
#define CART_READER_MARK_HEAD_SIZE 12u
#define CART_READER_MARKS_HEAD_SIZE 12u
#define CART_READER_MARK_SIZE     212u
#define CART_READER_EXCERPT_MAX   96u   /* including NUL */
#define CART_READER_NOTE_MAX      1024u /* bytes of UTF-8 in MARK */
#define CART_READER_KEEP          0xFFFFu
#define CART_READER_LOOKUP_SIZE   20u
#define CART_READER_WORD_SIZE     16u
#define CART_READER_WORD_MAX      255u  /* bytes */
#define CART_READER_ENTRIES       4u    /* at most, of one LOOKUP */
#define CART_READER_MEANING_MAX   1000u /* bytes, of the definition too */

typedef struct {
    uint32_t chapter;
    uint32_t offset;
} cart_reader_loc_t;

static inline void cart_reader_loc_encode(cart_wr_t *w, cart_reader_loc_t l)
{
    cart_wr_u32(w, l.chapter);
    cart_wr_u32(w, l.offset);
}

static inline cart_reader_loc_t cart_reader_loc_decode(cart_rd_t *r)
{
    cart_reader_loc_t l;
    l.chapter = cart_rd_u32(r);
    l.offset = cart_rd_u32(r);
    return l;
}

/* A pair of u32 is the whole body of LOAD_CHAPTER, RESOLVE, the OPEN and
 * LOAD_CHAPTER results, and a lone location. */
static inline void cart_reader_pair_encode(cart_wr_t *w, uint32_t a, uint32_t b)
{
    cart_wr_u32(w, a);
    cart_wr_u32(w, b);
}

static inline bool cart_reader_pair_decode(const uint8_t *buf, size_t len, uint32_t *a, uint32_t *b)
{
    cart_rd_t r = cart_rd_init(buf, len);
    *a = cart_rd_u32(&r);
    *b = cart_rd_u32(&r);
    return cart_rd_done(&r);
}

typedef enum {
    CART_READER_SOURCE_URI = 1, /* path or URI the host can open */
    CART_READER_SOURCE_BLOB = 2 /* CART_TYPE_BLOB, copied before the call returns */
} cart_reader_source_kind_t;

typedef struct {
    cart_reader_source_kind_t kind;
    cart_handle_t             blob;    /* BLOB only, else 0 */
    const uint8_t            *uri;     /* URI only, borrowed, not terminated */
    uint16_t                  uri_len;
} cart_reader_source_t;

static inline bool cart_reader_source_ok(const cart_reader_source_t *s)
{
    if (s->kind == CART_READER_SOURCE_BLOB) return s->blob != CART_HANDLE_INVALID && s->uri_len == 0u;
    return s->kind == CART_READER_SOURCE_URI && s->blob == CART_HANDLE_INVALID && s->uri &&
           s->uri_len != 0u && s->uri_len <= CART_READER_URI_MAX &&
           cart_utf8_valid(s->uri, s->uri_len);
}

static inline void cart_reader_source_encode(cart_wr_t *w, const cart_reader_source_t *s)
{
    if (!cart_reader_source_ok(s)) {
        w->bad = true;
        return;
    }
    cart_wr_u16(w, (uint16_t)s->kind);
    cart_wr_u16(w, s->uri_len);
    cart_wr_u32(w, s->blob);
    cart_wr_bytes(w, s->uri, s->uri_len);
}

static inline bool cart_reader_source_decode(const uint8_t *buf, size_t len, cart_reader_source_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    const uint16_t kind = cart_rd_u16(&r);
    out->uri_len = cart_rd_u16(&r);
    out->blob = cart_rd_u32(&r);
    out->uri = cart_rd_take(&r, out->uri_len);
    if (!cart_rd_done(&r) || (kind != CART_READER_SOURCE_URI && kind != CART_READER_SOURCE_BLOB)) {
        return false;
    }
    out->kind = (cart_reader_source_kind_t)kind;
    return cart_reader_source_ok(out);
}

typedef struct {
    cart_handle_t     doc;
    cart_reader_loc_t at;     /* any location on the wanted page */
    uint16_t          width;
    uint16_t          height;
    uint8_t           format; /* cart_pixel_fmt_t */
    uint8_t           hint;   /* cart_refresh_hint_t, copied to the surface */
} cart_reader_render_t;

static inline void cart_reader_render_encode(cart_wr_t *w, const cart_reader_render_t *q)
{
    cart_wr_u32(w, q->doc);
    cart_reader_loc_encode(w, q->at);
    cart_wr_u16(w, q->width);
    cart_wr_u16(w, q->height);
    cart_wr_u8(w, q->format);
    cart_wr_u8(w, q->hint);
    cart_wr_u16(w, 0u);
}

static inline bool cart_reader_render_decode(const uint8_t *buf, size_t len, cart_reader_render_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->doc = cart_rd_u32(&r);
    out->at = cart_reader_loc_decode(&r);
    out->width = cart_rd_u16(&r);
    out->height = cart_rd_u16(&r);
    out->format = cart_rd_u8(&r);
    out->hint = cart_rd_u8(&r);
    cart_rd_zero(&r, 2u);
    return cart_rd_done(&r) && out->width != 0u && out->height != 0u &&
           out->format >= CART_PIX_I1 && out->format <= CART_PIX_RGBA8888 &&
           out->hint <= CART_REFRESH_FULL;
}

enum {
    CART_READER_PAGE_FIRST = 1u << 0, CART_READER_PAGE_LAST = 1u << 1,
    CART_READER_PAGE_BOOKMARK = 1u << 2, /* has one */
    CART_READER_PAGE_MARKS = 1u << 3,    /* LOOK may find a mark */
    CART_READER_PAGE_ENGLISH = 1u << 4,  /* and there is a dictionary: vocabulary has an effect */
    CART_READER_PAGE_GLOSSES = 1u << 5,  /* LOOK may find a word with one */
    CART_READER_PAGE_FLAGS = 63u
};

/* prev equals start on the first page of the book, next on the last one. */
typedef struct {
    cart_reader_loc_t start;
    cart_reader_loc_t prev;
    cart_reader_loc_t next;
    uint32_t          flags;
} cart_reader_page_t;

static inline void cart_reader_page_encode(cart_wr_t *w, const cart_reader_page_t *p)
{
    cart_reader_loc_encode(w, p->start);
    cart_reader_loc_encode(w, p->prev);
    cart_reader_loc_encode(w, p->next);
    cart_wr_u32(w, p->flags);
}

static inline bool cart_reader_page_decode(const uint8_t *buf, size_t len, cart_reader_page_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->start = cart_reader_loc_decode(&r);
    out->prev = cart_reader_loc_decode(&r);
    out->next = cart_reader_loc_decode(&r);
    out->flags = cart_rd_u32(&r);
    return cart_rd_done(&r) &&
           (out->flags & ~(uint32_t)CART_READER_PAGE_FLAGS) == 0u;
}

typedef struct {
    cart_handle_t doc;
    uint32_t      offset;
    uint16_t      limit;
} cart_reader_toc_req_t;

static inline void cart_reader_toc_req_encode(cart_wr_t *w, const cart_reader_toc_req_t *q)
{
    cart_wr_u32(w, q->doc);
    cart_wr_u32(w, q->offset);
    cart_wr_u16(w, q->limit);
    cart_wr_u16(w, 0u);
}

static inline bool cart_reader_toc_req_decode(const uint8_t *buf, size_t len, cart_reader_toc_req_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->doc = cart_rd_u32(&r);
    out->offset = cart_rd_u32(&r);
    out->limit = cart_rd_u16(&r);
    cart_rd_zero(&r, 2u);
    return cart_rd_done(&r) && out->limit != 0u;
}

typedef struct {
    uint32_t next_offset;
    uint16_t count;
    bool     end;
} cart_reader_toc_head_t;

static inline void cart_reader_toc_head_encode(cart_wr_t *w, const cart_reader_toc_head_t *h)
{
    cart_wr_u32(w, h->next_offset);
    cart_wr_u16(w, h->count);
    cart_wr_u16(w, h->end ? 1u : 0u);
}

static inline bool cart_reader_toc_head_decode(const uint8_t *buf, size_t len,
                                               cart_reader_toc_head_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->next_offset = cart_rd_u32(&r);
    out->count = cart_rd_u16(&r);
    const uint16_t flags = cart_rd_u16(&r);
    out->end = flags == 1u;
    return cart_rd_done(&r) && flags <= 1u;
}

typedef enum {
    CART_READER_CHAPTER_READY = 0, CART_READER_CHAPTER_PENDING = 1, CART_READER_CHAPTER_FAILED = 2
} cart_reader_chapter_t;

typedef struct {
    uint32_t chapters;
    uint32_t ready;
    uint32_t failed;
    uint32_t parts;
    uint8_t  chapter; /* cart_reader_chapter_t */
} cart_reader_state_t;

static inline void cart_reader_state_encode(cart_wr_t *w, const cart_reader_state_t *s)
{
    cart_wr_u32(w, s->chapters);
    cart_wr_u32(w, s->ready);
    cart_wr_u32(w, s->failed);
    cart_wr_u32(w, s->parts);
    cart_wr_u32(w, s->chapter);
}

static inline bool cart_reader_state_decode(const uint8_t *buf, size_t len, cart_reader_state_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->chapters = cart_rd_u32(&r);
    out->ready = cart_rd_u32(&r);
    out->failed = cart_rd_u32(&r);
    out->parts = cart_rd_u32(&r);
    const uint32_t chapter = cart_rd_u32(&r);
    out->chapter = (uint8_t)chapter;
    return cart_rd_done(&r) && chapter <= CART_READER_CHAPTER_FAILED && out->parts <= CART_READER_PARTS;
}

static inline cart_event_t cart_reader_news_encode(uint16_t svc_id, uint32_t app_gen)
{
    return (cart_event_t){
        .type = CART_EV_SERVICE, .source_svc_id = svc_id, .target_app_gen = app_gen, .coalesce_key = 1u
    };
}

static inline bool cart_reader_news_decode(const cart_event_t *ev, uint16_t svc_id)
{
    return ev->type == CART_EV_SERVICE && ev->source_svc_id == svc_id && ev->payload_len == 0u;
}

typedef struct {
    cart_reader_loc_t at;
    uint16_t          level; /* 0 = top */
    uint8_t           state; /* cart_reader_chapter_t */
    char              title[CART_READER_TITLE_MAX];
} cart_reader_toc_t;

static inline void cart_reader_toc_encode(cart_wr_t *w, const cart_reader_toc_t *t)
{
    cart_reader_loc_encode(w, t->at);
    cart_wr_u16(w, t->level);
    cart_wr_u16(w, t->state);
    cart_wr_str(w, t->title, sizeof(t->title));
}

static inline bool cart_reader_toc_decode(cart_rd_t *r, cart_reader_toc_t *out)
{
    out->at = cart_reader_loc_decode(r);
    out->level = cart_rd_u16(r);
    const uint16_t state = cart_rd_u16(r);
    out->state = (uint8_t)state;
    cart_rd_str(r, out->title, sizeof(out->title));
    return !r->bad && state <= CART_READER_CHAPTER_FAILED;
}

typedef enum { /* between paragraphs */
    CART_READER_GAP_NORMAL = 0, CART_READER_GAP_NONE = 1, CART_READER_GAP_WIDE = 2, CART_READER_GAP_WIDER = 3
} cart_reader_gap_t;

typedef struct {
    uint16_t font_px;      /* 8..96 */
    uint16_t line_percent; /* 100..300 */
    uint16_t margin_x;
    uint16_t margin_y;
    bool     justify;
    uint16_t vocabulary;   /* this many of the most common words need no gloss; 0 = no glosses */
    uint8_t  gap;          /* cart_reader_gap_t */
    bool     flush;        /* paragraphs start without an indent */
    bool     no_pictures;
} cart_reader_style_t;

static inline bool cart_reader_style_ok(const cart_reader_style_t *s)
{
    return s->font_px >= 8u && s->font_px <= 96u && s->line_percent >= 100u && s->line_percent <= 300u &&
           s->gap <= CART_READER_GAP_WIDER;
}

static inline void cart_reader_style_encode(cart_wr_t *w, cart_handle_t doc, const cart_reader_style_t *s)
{
    cart_wr_u32(w, doc);
    cart_wr_u16(w, s->font_px);
    cart_wr_u16(w, s->line_percent);
    cart_wr_u16(w, s->margin_x);
    cart_wr_u16(w, s->margin_y);
    cart_wr_u8(w, s->justify ? 1u : 0u);
    cart_wr_u8(w, (uint8_t)(s->gap | (s->flush ? 4u : 0u) | (s->no_pictures ? 8u : 0u)));
    cart_wr_u16(w, s->vocabulary);
}

static inline bool cart_reader_style_decode(const uint8_t *buf, size_t len, cart_handle_t *out_doc,
                                            cart_reader_style_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    *out_doc = cart_rd_u32(&r);
    out->font_px = cart_rd_u16(&r);
    out->line_percent = cart_rd_u16(&r);
    out->margin_x = cart_rd_u16(&r);
    out->margin_y = cart_rd_u16(&r);
    const uint8_t justify = cart_rd_u8(&r), more = cart_rd_u8(&r);
    out->gap = more & 3u;
    out->flush = (more & 4u) != 0u;
    out->no_pictures = (more & 8u) != 0u;
    out->vocabulary = cart_rd_u16(&r);
    out->justify = justify == 1u;
    return cart_rd_done(&r) && justify <= 1u && more <= 15u && cart_reader_style_ok(out);
}

static inline bool cart_reader_style_same(const cart_reader_style_t *a, const cart_reader_style_t *b)
{
    return a->font_px == b->font_px && a->line_percent == b->line_percent && a->margin_x == b->margin_x &&
           a->margin_y == b->margin_y && a->justify == b->justify && a->vocabulary == b->vocabulary &&
           a->gap == b->gap && a->flush == b->flush && a->no_pictures == b->no_pictures;
}

/* What a tap does: as the key of that number, or something there is no key for.
 * These numbers are kept in files. New ones go at the end. */
typedef enum {
    CART_READER_TAP_NONE = 0, CART_READER_TAP_BACK = CART_KEY_BACK, CART_READER_TAP_MENU = CART_KEY_MENU,
    CART_READER_TAP_PREV = CART_KEY_PREV, CART_READER_TAP_NEXT = CART_KEY_NEXT,
    CART_READER_TAP_CONTENTS = 64,
    CART_READER_TAP_MARKS = 65,    /* the list of them */
    CART_READER_TAP_BOOKMARK = 66, /* on this page, or off */
    CART_READER_TAP_CLEAN = 67     /* draws the page once more without traces of others */
} cart_reader_tap_t;

static inline bool cart_reader_tap_ok(uint32_t tap)
{
    return tap == CART_READER_TAP_NONE || tap == CART_READER_TAP_BACK || tap == CART_READER_TAP_MENU ||
           tap == CART_READER_TAP_PREV || tap == CART_READER_TAP_NEXT ||
           (tap >= CART_READER_TAP_CONTENTS && tap <= CART_READER_TAP_CLEAN);
}

static inline void cart_reader_taps_encode(cart_wr_t *w, const uint8_t taps[CART_READER_TAPS])
{
    cart_wr_bytes(w, taps, CART_READER_TAPS);
    for (uint32_t i = CART_READER_TAPS; i < CART_READER_TAPS_SIZE; ++i) cart_wr_u8(w, 0u);
}

static inline bool cart_reader_taps_decode(const uint8_t *buf, size_t len, uint8_t out[CART_READER_TAPS])
{
    cart_rd_t r = cart_rd_init(buf, len);
    bool menu = false, ok = true;
    for (uint32_t i = 0u; i < CART_READER_TAPS; ++i) {
        out[i] = cart_rd_u8(&r);
        ok = ok && cart_reader_tap_ok(out[i]);
        menu = menu || out[i] == CART_READER_TAP_MENU;
    }
    cart_rd_zero(&r, CART_READER_TAPS_SIZE - CART_READER_TAPS);
    return cart_rd_done(&r) && ok && menu;
}

/* ---- Selection and marks ---- */

typedef enum {
    CART_READER_SELECT_LOOK = 0,   /* changes nothing; the mark at the point, or a word that has a gloss */
    CART_READER_SELECT_CLEAR = 1,
    CART_READER_SELECT_WORD = 2,   /* the word or the character at the point */
    CART_READER_SELECT_EXTEND = 3, /* from there, or from the other end, to the point */
    CART_READER_SELECT_GRAB = 4    /* the end nearer to the point is what EXTEND moves */
} cart_reader_select_t;

static inline void cart_reader_select_encode(cart_wr_t *w, cart_handle_t doc, cart_reader_select_t how,
                                             int16_t x, int16_t y)
{
    cart_wr_u32(w, doc);
    cart_wr_u16(w, (uint16_t)how);
    cart_wr_u16(w, 0u);
    cart_wr_u16(w, (uint16_t)x);
    cart_wr_u16(w, (uint16_t)y);
}

static inline bool cart_reader_select_decode(const uint8_t *buf, size_t len, cart_handle_t *doc,
                                             cart_reader_select_t *how, int16_t *x, int16_t *y)
{
    cart_rd_t r = cart_rd_init(buf, len);
    *doc = cart_rd_u32(&r);
    const uint16_t h = cart_rd_u16(&r);
    cart_rd_zero(&r, 2u);
    const uint16_t px = cart_rd_u16(&r), py = cart_rd_u16(&r);
    *how = (cart_reader_select_t)(h <= CART_READER_SELECT_GRAB ? h : 0u);
    memcpy(x, &px, sizeof(*x));
    memcpy(y, &py, sizeof(*y));
    return cart_rd_done(&r) && h <= CART_READER_SELECT_GRAB;
}

enum {
    CART_READER_SELECTION_WORD = 1u << 0,  /* worth a LOOKUP */
    CART_READER_SELECTION_OTHERS = 1u << 1 /* mark is a number of the service the book is from */
};

/* length 0: nothing is selected. top and bottom are where it is on the page. */
typedef struct {
    cart_reader_loc_t at;
    uint32_t          length;
    uint32_t          mark; /* LOOK only, 0 = none */
    uint16_t          style; /* of the mark, cart_reader_line_t */
    uint16_t          top;
    uint16_t          bottom;
    uint16_t          flags;
} cart_reader_selection_t;

static inline void cart_reader_selection_encode(cart_wr_t *w, const cart_reader_selection_t *s)
{
    cart_reader_loc_encode(w, s->at);
    cart_wr_u32(w, s->length);
    cart_wr_u32(w, s->mark);
    cart_wr_u16(w, s->style);
    cart_wr_u16(w, s->top);
    cart_wr_u16(w, s->bottom);
    cart_wr_u16(w, s->flags);
}

static inline bool cart_reader_selection_decode(const uint8_t *buf, size_t len, cart_reader_selection_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->at = cart_reader_loc_decode(&r);
    out->length = cart_rd_u32(&r);
    out->mark = cart_rd_u32(&r);
    out->style = cart_rd_u16(&r);
    out->top = cart_rd_u16(&r);
    out->bottom = cart_rd_u16(&r);
    out->flags = cart_rd_u16(&r);
    return cart_rd_done(&r) && out->style <= 3u && out->flags <= (CART_READER_SELECTION_WORD | CART_READER_SELECTION_OTHERS);
}

typedef enum {
    CART_READER_LINE = 0, CART_READER_DASHES = 1, CART_READER_WAVE = 2, CART_READER_REVERSE = 3
} cart_reader_line_t;

typedef struct {
    cart_handle_t  doc;
    uint32_t       mark;     /* 0 = a new one */
    uint16_t       style;    /* cart_reader_line_t or CART_READER_KEEP */
    uint16_t       note_len; /* 0 removes it; or CART_READER_KEEP */
    const uint8_t *note;     /* borrowed, not terminated */
} cart_reader_mark_req_t;

static inline bool cart_reader_mark_req_ok(const cart_reader_mark_req_t *q)
{
    if (q->style > CART_READER_REVERSE && (q->style != CART_READER_KEEP || q->mark == 0u)) return false;
    if (q->note_len == CART_READER_KEEP || q->note_len == 0u) return true;
    return q->note_len <= CART_READER_NOTE_MAX && q->note && cart_utf8_valid(q->note, q->note_len);
}

static inline void cart_reader_mark_req_encode(cart_wr_t *w, const cart_reader_mark_req_t *q)
{
    if (!cart_reader_mark_req_ok(q)) {
        w->bad = true;
        return;
    }
    cart_wr_u32(w, q->doc);
    cart_wr_u32(w, q->mark);
    cart_wr_u16(w, q->style);
    cart_wr_u16(w, q->note_len);
    if (q->note_len != CART_READER_KEEP) cart_wr_bytes(w, q->note, q->note_len);
}

static inline bool cart_reader_mark_req_decode(const uint8_t *buf, size_t len, cart_reader_mark_req_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->doc = cart_rd_u32(&r);
    out->mark = cart_rd_u32(&r);
    out->style = cart_rd_u16(&r);
    out->note_len = cart_rd_u16(&r);
    out->note = out->note_len != CART_READER_KEEP ? cart_rd_take(&r, out->note_len) : NULL;
    return cart_rd_done(&r) && cart_reader_mark_req_ok(out);
}

typedef struct {
    uint32_t next_offset;
    uint16_t count;
    bool     end;
    uint32_t total;
} cart_reader_marks_head_t;

static inline void cart_reader_marks_head_encode(cart_wr_t *w, const cart_reader_marks_head_t *h)
{
    cart_wr_u32(w, h->next_offset);
    cart_wr_u16(w, h->count);
    cart_wr_u16(w, h->end ? 1u : 0u);
    cart_wr_u32(w, h->total);
}

static inline bool cart_reader_marks_head_decode(const uint8_t *buf, size_t len, cart_reader_marks_head_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->next_offset = cart_rd_u32(&r);
    out->count = cart_rd_u16(&r);
    const uint16_t flags = cart_rd_u16(&r);
    out->end = flags == 1u;
    out->total = cart_rd_u32(&r);
    return cart_rd_done(&r) && flags <= 1u;
}

enum {
    CART_READER_MARK_BOOKMARK = 1u << 0, /* length is 0 */
    CART_READER_MARK_NOTE = 1u << 1,
    CART_READER_MARK_LOST = 1u << 2,     /* the text is not what it was; at is where it used to be */
    CART_READER_MARK_FLAGS = 7u
};

typedef struct {
    cart_reader_loc_t at;
    uint32_t          length;
    uint32_t          mark;
    uint16_t          style; /* cart_reader_line_t */
    uint16_t          flags;
    char              text[CART_READER_EXCERPT_MAX]; /* how they begin; line ends are spaces */
    char              note[CART_READER_EXCERPT_MAX];
} cart_reader_mark_t;

static inline void cart_reader_mark_encode(cart_wr_t *w, const cart_reader_mark_t *m)
{
    cart_reader_loc_encode(w, m->at);
    cart_wr_u32(w, m->length);
    cart_wr_u32(w, m->mark);
    cart_wr_u16(w, m->style);
    cart_wr_u16(w, m->flags);
    cart_wr_str(w, m->text, sizeof(m->text));
    cart_wr_str(w, m->note, sizeof(m->note));
}

static inline bool cart_reader_mark_decode(cart_rd_t *r, cart_reader_mark_t *out)
{
    out->at = cart_reader_loc_decode(r);
    out->length = cart_rd_u32(r);
    out->mark = cart_rd_u32(r);
    out->style = cart_rd_u16(r);
    out->flags = cart_rd_u16(r);
    cart_rd_str(r, out->text, sizeof(out->text));
    cart_rd_str(r, out->note, sizeof(out->note));
    return !r->bad && out->mark != 0u && out->style <= CART_READER_REVERSE &&
           (out->flags & ~(uint32_t)CART_READER_MARK_FLAGS) == 0u;
}

/* ---- Words ---- */

enum {
    CART_READER_WORD_UNMARKED = 0,
    CART_READER_WORD_KNOWN = 1,
    CART_READER_WORD_UNKNOWN = 2,
    CART_READER_WORD_FIXED = 3 /* from LOOKUP only: nothing can be kept */
};

typedef struct {
    cart_handle_t     doc;
    cart_reader_loc_t at;
    uint32_t          length;
    uint16_t          index;
    uint16_t          state; /* of MARK_WORD */
} cart_reader_lookup_t;

static inline void cart_reader_lookup_encode(cart_wr_t *w, const cart_reader_lookup_t *q)
{
    cart_wr_u32(w, q->doc);
    cart_reader_loc_encode(w, q->at);
    cart_wr_u32(w, q->length);
    cart_wr_u16(w, q->index);
    cart_wr_u16(w, q->state);
}

static inline bool cart_reader_lookup_decode(const uint8_t *buf, size_t len, cart_reader_lookup_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->doc = cart_rd_u32(&r);
    out->at = cart_reader_loc_decode(&r);
    out->length = cart_rd_u32(&r);
    out->index = cart_rd_u16(&r);
    out->state = cart_rd_u16(&r);
    return cart_rd_done(&r) && out->length != 0u && (out->index < CART_READER_ENTRIES || out->index == CART_READER_KEEP) &&
           out->state <= CART_READER_WORD_UNKNOWN;
}

/* What the blob holds, in this order. count 0: nothing was found. */
typedef struct {
    uint16_t state, index, count;
    uint16_t names_len, word_len, phonetic_len, meaning_len, definition_len;
} cart_reader_word_t;

static inline void cart_reader_word_encode(cart_wr_t *w, const cart_reader_word_t *h)
{
    cart_wr_u16(w, h->state);
    cart_wr_u16(w, h->index);
    cart_wr_u16(w, h->count);
    cart_wr_u16(w, h->names_len);
    cart_wr_u16(w, h->word_len);
    cart_wr_u16(w, h->phonetic_len);
    cart_wr_u16(w, h->meaning_len);
    cart_wr_u16(w, h->definition_len);
}

static inline bool cart_reader_word_decode(const uint8_t *buf, size_t len, cart_reader_word_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->state = cart_rd_u16(&r);
    out->index = cart_rd_u16(&r);
    out->count = cart_rd_u16(&r);
    out->names_len = cart_rd_u16(&r);
    out->word_len = cart_rd_u16(&r);
    out->phonetic_len = cart_rd_u16(&r);
    out->meaning_len = cart_rd_u16(&r);
    out->definition_len = cart_rd_u16(&r);
    return cart_rd_done(&r) && out->state <= CART_READER_WORD_FIXED && out->count <= CART_READER_ENTRIES &&
           (out->count == 0u ? out->index == 0u : out->index < out->count) && out->word_len <= CART_READER_WORD_MAX &&
           out->meaning_len <= CART_READER_MEANING_MAX && out->definition_len <= CART_READER_MEANING_MAX;
}

#endif /* CARTOS_READER_V1_H */
