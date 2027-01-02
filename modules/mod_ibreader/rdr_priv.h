#ifndef CARTOS_RDR_PRIV_H
#define CARTOS_RDR_PRIV_H

#include "cart_iku.h"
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
    void   (*random)(uint8_t *out, size_t n);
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
void       rdr_anchor_encode(cart_wr_t *w, const rdr_anchor_t *a);
bool       rdr_anchor_decode(cart_rd_t r, rdr_anchor_t *a);

/* What the files in cartos/user have in common. */
#define RDR_USER_PATH 33u
/* ending: four characters. Returns the length. */
size_t     rdr_user_path(uint64_t book, const char *ending, char path[RDR_USER_PATH]);

/* ---- rdr_marks.c: marks, notes and bookmarks ---- */
enum {
    RDR_MARK_DEAD = 1u << 0,   /* removed, or nothing this version can read: only kept */
    RDR_MARK_NOTE = 1u << 1,
    RDR_MARK_PLACED = 1u << 2, /* chapter and offset are where it is now */
    RDR_MARK_AWAY = 1u << 3    /* but in another chapter, and its own was not looked at yet */
};
typedef struct {
    uint32_t at, size;      /* in the file, with the four bytes of the size */
    uint32_t chapter, offset, length;
    uint32_t home, was;     /* chapter and offset as written */
    uint32_t text_size, text_crc; /* of that chapter then */
    uint8_t  style, flags;
    uint8_t  tried;         /* bit k: chapter home + k - 2 was looked through */
} rdr_mark_t;

typedef struct {
    uint16_t       tag;
    uint16_t       len;
    bool           drop;
    const uint8_t *data;
} rdr_field_t;

typedef struct {
    uint64_t    book;      /* 0 = none are kept */
    cart_err_t  err;       /* the file must stay as it is, and nothing of it is known */
    bool        damaged;   /* to be put aside before there is a new one */
    bool        moved;     /* a chapter is not what it was */
    rdr_mark_t *mark;      /* in the order of the file */
    uint32_t    count, cap;
    uint32_t    file_size; /* 0 = there is none */
    uint32_t    rev;       /* changes with every mark */
    rdr_field_t edit[16];  /* of the change under way, by tag */
    uint32_t    edits, nums;
    uint8_t     num[48];
    uint8_t     anchor[160];
} rdr_marks_t;

/* The text of one chapter. */
typedef struct {
    const char *text;
    uint32_t    size;
    uint32_t    crc;
    uint32_t    chapter;
} rdr_text_t;

/* ---- rdr_dict.c: the dictionary, one for all documents. Worker only ---- */
#define RDR_WORD_MAX  CART_READER_WORD_MAX
#define RDR_DICT_NAME 96u
#define RDR_ENTRY_MAX 64u /* a word, or a few that belong together */
#define RDR_GLOSS_MAX 96u
typedef struct {
    uint32_t hash, at; /* its record in the file */
} rdr_word_t;

/* One of the dictionary that a tap may mean. */
typedef struct {
    char     word[RDR_ENTRY_MAX];
    uint8_t  len, words;
    uint32_t from, to; /* in the text */
} rdr_sense_t;

/* Where a word was met, for a list of them. */
typedef struct {
    cart_rd_t gloss, sentence, surface;
    uint64_t  book;
    char      title[129];
    uint8_t   position[64];
    uint32_t  position_len;
} rdr_told_t;

typedef struct {
    const cart_sys_hal_t *sys;
    cart_file_api_t       files;
    cart_store_api_t      store;
    cart_dir_api_t        dirs;
    atomic_bool           held; /* any thread: something is in memory */
    char                  name[RDR_DICT_NAME]; /* in cartos/dict, "" = there is none */
    uint64_t              file_size;
    cart_err_t            err;
    uint32_t              commons, forms, blocks;
    uint32_t              at[5], size[5], crc[5]; /* of the sections */
    uint8_t              *part[3]; /* COMMON, FORMS and INDEX, NULL = not loaded */
    uint8_t              *block; /* of entries, the one wanted last */
    uint32_t              block_no, block_size;
    uint64_t              asked; /* what the entries below are for, 0 = nothing */
    rdr_sense_t           entry[CART_READER_ENTRIES + 1u];
    uint32_t              found, suits;
    /* rdr_words.c: those that are marked. file and what follows under sys's lock */
    uint8_t              *file;  /* all of it, NULL = there is none */
    uint32_t              file_len;
    const uint8_t        *writing; /* a file, maybe an older one */
    bool                  orphan;  /* which nobody else has any more */
    bool                  unsaved;
    uint64_t              due;
    uint32_t              records;
    bool                  damaged;
    cart_err_t            words_err; /* the file must stay as it is */
    rdr_word_t           *word;    /* in the order of their hashes */
    uint32_t              words, word_cap;
    rdr_word_t           *phrase;  /* unknown ones, by the hashes of their first words */
    uint32_t              phrases, phrase_cap;
    uint32_t              rev;   /* changes with every word */
    union { /* worker scratch, too large for the stack */
        char       word_buf[2][RDR_WORD_MAX];
        uint8_t    look[256];
        rdr_told_t told;
    } scratch;
} rdr_dict_t;

/* Finds a file that suits, unless one is loaded. */
void       rdr_dict_look(rdr_dict_t *k);
bool       rdr_dict_there(const rdr_dict_t *k);
/* What is not loaded yet. Fails at once after it has failed, until the next look. */
cart_err_t rdr_dict_load(rdr_dict_t *k);
void       rdr_dict_free(rdr_dict_t *k);
/* As words are looked up. Returns the length, 0 = not a word. */
uint32_t   rdr_dict_normal(const char *s, uint32_t n, char out[RDR_WORD_MAX]);
/* The meaning for above the word that begins here, or the phrase, if that ends before
 * last. Without one *to is the end of the word. */
bool       rdr_dict_gloss(rdr_dict_t *k, const rdr_text_t *t, uint32_t at, uint32_t last, uint32_t vocabulary,
                          uint32_t *to, cart_rd_t *out);
/* The word around this, and whether it has one or is in a phrase that has. */
bool       rdr_dict_glossed(rdr_dict_t *k, const rdr_text_t *t, uint32_t at, uint32_t vocabulary, uint32_t *from, uint32_t *to);

typedef struct {
    rdr_text_t        t;
    uint64_t          book;       /* tells documents apart */
    cart_reader_loc_t at;
    uint32_t          length;
    uint32_t          vocabulary;
} rdr_ask_t;
/* text needs room for RDR_LOOKUP_TEXT bytes. */
cart_err_t rdr_dict_lookup(rdr_dict_t *k, const rdr_ask_t *a, uint32_t index, cart_reader_word_t *head, cart_wr_t *text);
#define RDR_LOOKUP_TEXT (2u * CART_READER_MEANING_MAX + 383u + CART_READER_ENTRIES * (RDR_ENTRY_MAX + 1u))
/* Until the next call. */
cart_err_t rdr_dict_entry(rdr_dict_t *k, const rdr_ask_t *a, uint32_t index, const rdr_sense_t **out);

/* Fills in the gloss of told. */
cart_err_t rdr_dict_mark(rdr_dict_t *k, const rdr_writer_t *by, const rdr_sense_t *e, uint32_t state, rdr_told_t *told);

void       rdr_words_load(rdr_dict_t *k);
void       rdr_words_free(rdr_dict_t *k);
/* UNMARKED, KNOWN or UNKNOWN; gloss may be empty. */
uint32_t   rdr_words_state(const rdr_dict_t *k, const char *w, uint32_t n, cart_rd_t *gloss);
/* The unknown phrases that begin with this word, one with every call; the rest of its words. */
#define RDR_PHRASE_FIRST UINT32_MAX
bool       rdr_words_phrase(const rdr_dict_t *k, const char *first, uint32_t n, uint32_t *i, cart_rd_t *phrase, cart_rd_t *gloss);
cart_err_t rdr_words_can(const rdr_dict_t *k);
cart_err_t rdr_words_set(rdr_dict_t *k, const rdr_writer_t *by, const char *w, uint32_t n, uint32_t state, const rdr_told_t *told);
/* Any thread: writes what has changed; makes it due now; microseconds until it is, UINT64_MAX = never. */
void       rdr_words_save(rdr_dict_t *k);
void       rdr_words_hurry(rdr_dict_t *k);
uint64_t   rdr_words_wait(const rdr_dict_t *k);
bool       rdr_words_busy(const rdr_dict_t *k);

/* ---- rdr_remote.c: a book of another module. Worker only ---- */
#define RDR_SLOTS 3u /* chapters open at once: this, the next, and one that replaces either */
struct rdr_doc;
typedef struct {
    struct rdr_doc *doc;
    void           *file; /* NULL = free */
    uint64_t        size;
    ikb_io_t        io;
} rdr_slot_t;

typedef struct {
    void               *book;
    cart_book_t         info;
    uint64_t           *sums;
    uint32_t           *uid;
    atomic_uint        *length;  /* of its text + 1, 0 = not known. Any thread */
    rdr_slot_t          slot[RDR_SLOTS];
    cart_book_part_t    part;    /* too large for the stack */
    cart_book_chapter_t chapter;
    cart_book_mark_t   *mark;
    uint32_t            marks, cap;
    uint32_t            marked;  /* chapter + 1 they are of */
    uint32_t            rev;
} rdr_remote_t;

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
    uint32_t            rev;     /* of the marks on it */
    uint32_t            words;   /* and of the known words */
    uint32_t            others;  /* and of the marks of others */
    uint32_t            sel_from, sel_to; /* selected on it, 0 and 0 = nothing */
    uint8_t             rows[];
} rdr_page_t;

/* ---- rdr_doc.c ---- */
typedef struct rdr_doc {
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
    bool               is_remote;
    cart_book_api_t    books;
    rdr_progress_t     left;   /* how it was left; not changed after OPEN */
    rdr_progress_t     now;    /* worker: and how it is */
    uint8_t            place_file[RDR_PLACE_FILE]; /* OPEN only */
    cart_reader_loc_t  place;  /* and where, for RENDER: see RDR_LEFT_PLACE */
    uint32_t           summed; /* worker: chapter + 1 of the sum below */
    uint32_t           sum;
    uint32_t           settled; /* worker: chapter + 1 whose marks were found */
    union { /* immutable once OPEN has succeeded, but for lengths learnt later */
        struct {
            ikb_reader_t    book;
            rd_ikb_source_t index;
        } ikb;
        rdr_epub_t epub;
        rdr_remote_t remote;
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
    rdr_marks_t        marks;  /* worker */
    rdr_dict_t        *dict;   /* worker */
    bool               english;
    struct {
        uint32_t chapter, from, to; /* from == to: nothing */
        uint32_t fixed_from, fixed_to; /* what EXTEND starts from */
    } sel;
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

void       rdr_marks_load(rdr_doc_t *d);
void       rdr_marks_free(rdr_doc_t *d);
/* Finds the marks that are in this chapter. */
void       rdr_marks_settle(rdr_doc_t *d, const rdr_text_t *t);
/* length 0 makes a bookmark. note_len may be CART_READER_KEEP. */
cart_err_t rdr_marks_add(rdr_doc_t *d, const rdr_writer_t *by, const rdr_text_t *t, uint32_t offset, uint32_t length,
                         const cart_reader_mark_req_t *q, uint32_t *out_mark);
cart_err_t rdr_marks_change(rdr_doc_t *d, const rdr_writer_t *by, const cart_reader_mark_req_t *q);
cart_err_t rdr_marks_remove(rdr_doc_t *d, const rdr_writer_t *by, uint32_t mark);
cart_err_t rdr_marks_list(rdr_doc_t *d, const cart_reader_toc_req_t *q, cart_wr_t *entries, cart_reader_marks_head_t *head);
/* data NULL: only the length. */
cart_err_t rdr_marks_note(rdr_doc_t *d, uint32_t mark, uint8_t *data, size_t cap, size_t *len);

/* True if the name of the document leads to another module; where the rest begins. */
bool       rdr_remote_is(const rdr_doc_t *d, size_t *name);
cart_err_t rdr_remote_open(rdr_doc_t *d, size_t name);
void       rdr_remote_close(rdr_doc_t *d);
cart_err_t rdr_remote_there(rdr_doc_t *d, uint32_t chapter);
/* Until the next call. */
const cart_book_chapter_t *rdr_remote_chapter(rdr_doc_t *d, uint32_t i);
void       rdr_remote_length(rdr_doc_t *d, uint32_t chapter, uint32_t size);
uint32_t   rdr_remote_rev(const rdr_doc_t *d);
void       rdr_remote_marks(rdr_doc_t *d, const rdr_text_t *t);
const cart_book_mark_t *rdr_remote_mark_at(const rdr_doc_t *d, uint32_t chapter, uint32_t offset);

/* ---- rdr_paint.c: what is drawn over a page, and what is under a finger ---- */
void       rdr_paint(rdr_doc_t *d, rdr_page_t *page);
/* A character, or none when the page has no text. */
typedef struct {
    uint32_t offset, length;
    bool     exact; /* the point is on it, not only near */
} rdr_hit_t;
rdr_hit_t  rdr_hit(rdr_doc_t *d, int16_t x, int16_t y);
void       rdr_extent(rdr_doc_t *d, uint32_t from, uint32_t to, uint16_t *top, uint16_t *bottom);

/* ---- Glosses, in rdr_paint.c ---- */
int32_t    rdr_gloss_px(uint16_t font_px);
/* From *from to *to, letters and what joins them; hyphen: that too. */
void       rdr_word_at(const char *text, uint32_t size, uint32_t at, bool hyphen, uint32_t *from, uint32_t *to);
bool       rdr_is_letter(const char *text, uint32_t size, uint32_t at);
/* This view of this book has them. Loads the dictionary. */
bool       rdr_doc_glosses(rdr_doc_t *d, const rdr_view_t *v);

cart_err_t rdr_doc_open(rdr_doc_t *d);
cart_err_t rdr_doc_select(rdr_doc_t *d, const rdr_view_t *v, cart_reader_loc_t at, cart_reader_select_t how,
                          int16_t x, int16_t y, cart_reader_selection_t *out);
cart_err_t rdr_doc_mark(rdr_doc_t *d, const rdr_writer_t *by, const cart_reader_mark_req_t *q, uint32_t *out_mark);
cart_err_t rdr_doc_bookmark(rdr_doc_t *d, const rdr_writer_t *by, const rdr_view_t *v, cart_reader_loc_t at, bool on);
cart_err_t rdr_doc_lookup(rdr_doc_t *d, const rdr_view_t *v, const cart_reader_lookup_t *q, cart_reader_word_t *head,
                          cart_wr_t *text);
cart_err_t rdr_doc_mark_word(rdr_doc_t *d, const rdr_writer_t *by, const rdr_view_t *v, const cart_reader_lookup_t *q);
rdr_anchor_t rdr_doc_anchor(rdr_doc_t *d, const rdr_text_t *t, uint32_t offset);
uint32_t   rdr_doc_uid(const rdr_doc_t *d, uint32_t chapter);
/* The page looks as it would if it were drawn now. */
bool       rdr_doc_fresh(const rdr_doc_t *d, const rdr_page_t *page);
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
