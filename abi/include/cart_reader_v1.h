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
 * Synchronous:
 *   SET_STYLE     doc:u32 font_px:u16 line_percent:u16 margin_x:u16 margin_y:u16
 *                 justify:u8 reserved:u8[3]     used by later RENDER     16 B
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
 * parts runs from 0 to CART_READER_PARTS over the whole book. */
#include "cart_abi_wire.h"

#define CART_READER_SERVICE "reader"
#define CART_READER_VERSION 1u

enum {
    CART_READER_OP_OPEN = 1, CART_READER_OP_LOAD_CHAPTER = 2, CART_READER_OP_RENDER = 3,
    CART_READER_OP_PREFETCH = 4, CART_READER_OP_GET_TOC = 5,
    CART_READER_OP_SET_STYLE = 16, CART_READER_OP_GET_PROGRESS = 17, CART_READER_OP_RESOLVE = 18,
    CART_READER_OP_GET_STATE = 19, CART_READER_OP_GET_PLACE = 20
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
#define CART_READER_STATE_SIZE    20u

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

enum { CART_READER_PAGE_FIRST = 1u << 0, CART_READER_PAGE_LAST = 1u << 1 };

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
           (out->flags & ~(uint32_t)(CART_READER_PAGE_FIRST | CART_READER_PAGE_LAST)) == 0u;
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

typedef struct {
    uint16_t font_px;      /* 8..96 */
    uint16_t line_percent; /* 100..300 */
    uint16_t margin_x;
    uint16_t margin_y;
    bool     justify;
} cart_reader_style_t;

static inline bool cart_reader_style_ok(const cart_reader_style_t *s)
{
    return s->font_px >= 8u && s->font_px <= 96u && s->line_percent >= 100u && s->line_percent <= 300u;
}

static inline void cart_reader_style_encode(cart_wr_t *w, cart_handle_t doc, const cart_reader_style_t *s)
{
    cart_wr_u32(w, doc);
    cart_wr_u16(w, s->font_px);
    cart_wr_u16(w, s->line_percent);
    cart_wr_u16(w, s->margin_x);
    cart_wr_u16(w, s->margin_y);
    cart_wr_u8(w, s->justify ? 1u : 0u);
    cart_wr_zero(w, 3u);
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
    const uint8_t justify = cart_rd_u8(&r);
    cart_rd_zero(&r, 3u);
    out->justify = justify == 1u;
    return cart_rd_done(&r) && justify <= 1u && cart_reader_style_ok(out);
}

#endif /* CARTOS_READER_V1_H */
