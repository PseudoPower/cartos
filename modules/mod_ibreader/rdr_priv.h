#ifndef CARTOS_RDR_PRIV_H
#define CARTOS_RDR_PRIV_H

#include "cart_reader_v1.h"
#include "mod_ibreader.h"

#include "reader/rd_font_builtin.h"
#include "reader/rd_session.h"
#include "rdr_shelf.h"

#include <stdatomic.h>

/* ---- rdr_font.c: ibreader faces over the shared font ---- */
#define RDR_FACES      12u /* one style needs 9: body, headings 1 to 3, each also raised */
#define RDR_ADVANCES   1024u
#define RDR_GLYPH_SIDE 192u

typedef struct rdr_font rdr_font_t;
typedef struct {
    rd_face_t   face;
    rdr_font_t *owner;
} rdr_face_t;

struct rdr_font {
    cart_font_t *font;
    bool         two_tone;
    rdr_face_t   face[RDR_FACES];
    uint32_t     next;
    struct {
        uint32_t codepoint;
        uint16_t px; /* 0 = empty */
        int16_t  advance;
    } advance[RDR_ADVANCES];
    uint8_t glyph[RDR_GLYPH_SIDE * RDR_GLYPH_SIDE];
};

void rdr_font_init(rdr_font_t *f, cart_font_t *font, bool two_tone, rd_font_t *out);

/* ---- Budget: everything ibreader allocates for one document ---- */
typedef struct {
    const cart_sys_hal_t *sys;
    size_t                limit;
    size_t                used;
    bool                  refused;   /* the limit, not the heap, said no */
    atomic_bool           cancelled; /* fail everything so that a running job ends soon */
} rdr_budget_t;

void *rdr_budget_alloc(void *budget, size_t n);
void  rdr_budget_free(void *budget, void *p);

/* ---- rdr_image.c: JPEG and PNG inside the budget ---- */
rd_image_decoder_t rdr_image_decoder(rdr_budget_t *budget);

/* ---- rdr_place.c: where a book was left ---- */
/* A place that can be found again when the text has changed a little. */
typedef struct {
    uint32_t uid;       /* of the chapter */
    uint32_t chapter;
    uint32_t offset;
    uint32_t text_size; /* of the chapter; these two tell whether it is the same */
    uint32_t text_crc;
    uint32_t parts;     /* of the book, as in reader v1 */
    uint8_t  quote_len;
    char     quote[96]; /* what the place starts with */
} rdr_anchor_t;

typedef struct {
    uint64_t     book; /* 0 = its place is not kept */
    rdr_anchor_t at;
    bool         finished; /* the last page was shown */
    uint32_t     sequence; /* counts how often it was written */
} rdr_progress_t;

typedef struct {
    uint64_t now;        /* Unix seconds, 0 = not known */
    uint8_t  device[16]; /* all 0 = has no name */
} rdr_writer_t;

/* A file, about 200 bytes now: there is room for fields to come. */
#define RDR_PLACE_FILE 384u
/* NOT_FOUND when there is none, or it is damaged: a new one may take its place.
 * Any other error: there is one that must stay as it is. */
cart_err_t rdr_place_load(const cart_file_api_t *files, uint64_t book, uint8_t buf[RDR_PLACE_FILE], rdr_progress_t *out);
size_t     rdr_place_encode(uint8_t buf[RDR_PLACE_FILE], const rdr_progress_t *p, const rdr_writer_t *by);
cart_err_t rdr_place_save(const cart_store_api_t *store, uint64_t book, const uint8_t *buf, size_t n);
void       rdr_anchor_set(rdr_anchor_t *a, const char *text, uint32_t size, uint32_t offset); /* offset and quote */
bool       rdr_anchor_find(const rdr_anchor_t *a, const char *text, uint32_t size, uint32_t near, uint32_t *out);

/* ---- Pages ---- */
typedef struct {
    uint16_t            width;
    uint16_t            height;
    uint8_t             format;
    cart_reader_style_t style;
} rdr_view_t;

typedef struct {
    cart_surface_desc_t desc; /* first: callbacks get its address */
    atomic_uint         refs;
    mod_ibreader_t     *m;
    cart_mem_ledger_t  *ledger;
    cart_mem_ticket_t   ticket;
    size_t              bytes;
    bool                drawn;   /* view, meta and the range below are valid */
    rdr_view_t          view;
    cart_reader_page_t  meta;
    rdr_anchor_t        anchor;  /* of its start */
    uint32_t            from;    /* offsets of the chapter that lead to this page */
    uint32_t            last;
    uint8_t             rows[];
} rdr_page_t;

/* ---- rdr_doc.c ---- */
typedef struct {
    atomic_uint        refs;
    mod_ibreader_t    *m;
    cart_host_t       *host;
    uint32_t           app_gen;
    cart_mem_ticket_t  ticket; /* this struct, the budget and the blob copy */

    /* Worker only, and whoever drops the last reference. */
    rdr_budget_t       budget;
    cart_file_api_t    files;
    void              *file;
    uint8_t           *copy; /* of the blob, instead of file */
    uint64_t           size;
    cart_err_t         io_err;
    uint16_t           uri_len;
    uint8_t            uri[CART_READER_URI_MAX];
    ikb_io_t           io;
    bool               is_epub;
    rdr_progress_t     left;   /* how it was left; not changed after OPEN */
    rdr_progress_t     now;    /* worker: and how it is */
    uint8_t            place_file[RDR_PLACE_FILE]; /* OPEN only */
    cart_reader_loc_t  place;  /* and where, for RENDER: see RDR_LEFT_PLACE */
    uint32_t           summed; /* worker: chapter + 1 of the sum below */
    uint32_t           sum;
    union { /* immutable once OPEN has succeeded, but for lengths learnt later */
        struct {
            ikb_reader_t    book;
            rd_ikb_source_t index;
        } ikb;
        rdr_epub_t epub;
    };
    bool               shelved; /* an EPUB whose chapters are kept on the card */
    char               finished[17]; /* key of the file that is open instead of the archive */
    bool               spoilt;  /* and it is damaged */
    bool               last_try;/* no memory to gain for the next step */
    rdr_shelf_t        shelf;
    cart_store_api_t   store;
    cart_dir_api_t     dirs;
    const atomic_bool *urgent;
    uint32_t           chapters;
    uint32_t           toc_entries;
    const uint64_t    *prefix; /* sizes of the chapters, added up; chapters + 1 */
    rd_source_t        source;
    rd_font_t          font;
    rd_image_decoder_t images;
    rd_session_t       session;
    bool               in_session;
    rdr_view_t         laid_out;
    union {
        rdr_font_t        faces; /* with a shared font */
        rd_builtin_font_t plain; /* without */
    };

    /* Under the module's lock. */
    cart_reader_style_t style;
    bool                shown;      /* last_* are valid */
    rdr_view_t          last_view;
    cart_reader_page_t  last_meta;
    rdr_page_t         *spare;      /* the one page PREFETCH may keep */
    bool                spare_due;  /* a queued or running PREFETCH will leave it */
    bool                spare_taken;/* a queued RENDER waits for that */
    size_t              spare_bytes;
    bool                over;       /* worker: the conversion is */
    /* Main thread only. */
    bool                asked;
    rdr_view_t          asked_view;
} rdr_doc_t;

cart_err_t rdr_doc_open(rdr_doc_t *d);
void       rdr_doc_close(rdr_doc_t *d);
cart_err_t rdr_doc_draw(rdr_doc_t *d, const rdr_view_t *view, cart_reader_loc_t at, rdr_page_t *page);
cart_err_t rdr_doc_load(rdr_doc_t *d, uint32_t chapter, uint32_t *out_length);
cart_err_t rdr_doc_toc(rdr_doc_t *d, const cart_reader_toc_req_t *q, cart_wr_t *entries,
                       cart_reader_toc_head_t *head);
/* Worker. The place an entry of an EPUB's contents stands for is looked up only
 * when it is asked for: until then its offset is RDR_TOC_PLACE + its number. */
#define RDR_TOC_PLACE 0x80000000u
#define RDR_LEFT_PLACE 0xFFFFFFFEu /* the same for the place where the book was left */
cart_err_t rdr_doc_locate(rdr_doc_t *d, cart_reader_loc_t *at);
/* Worker: a little more of the conversion. False when there is nothing left to do. */
bool       rdr_doc_step(rdr_doc_t *d, bool *news);
/* Any thread. */
void              rdr_doc_state(const rdr_doc_t *d, uint32_t chapter, cart_reader_state_t *out);
uint32_t          rdr_doc_parts(const rdr_doc_t *d, const cart_reader_page_t *at);
cart_reader_loc_t rdr_doc_resolve(const rdr_doc_t *d, uint32_t parts);
bool              rdr_view_ok(const rdr_view_t *v);
bool              rdr_view_same(const rdr_view_t *a, const rdr_view_t *b);

#endif /* CARTOS_RDR_PRIV_H */
