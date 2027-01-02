#ifndef CARTOS_RDR_SHELF_H
#define CARTOS_RDR_SHELF_H

/* Chapters of an EPUB, converted once and kept on the card:
 *
 *   .cartos/books/<key>/00012.ikc   a chapter that is done
 *   .cartos/books/<key>/00012.loc   what the contents lead to in it, if anything
 *   .cartos/books/<key>.ikb         all of it, in place of that directory
 *
 * The key stands for what is in the book and for the way it is converted, not for
 * its name. A file has its name only once it is complete, so whatever is there
 * can be used, and the work goes on with what is not. */
#include "cart_dir.h"
#include "cart_file.h"
#include "cart_store.h"
#include "rdr_epub.h"

typedef struct {
    cart_file_api_t  files;
    cart_store_api_t store;
    cart_dir_api_t   dirs;
    ikb_alloc_t      alloc;
    bool           (*urgent)(void *ctx); /* someone waits for the worker */
    void            *urgent_ctx;
} rdr_shelf_cfg_t;

enum { RDR_PENDING = 0, RDR_READY = 1, RDR_FAILED = 2 };

typedef enum {
    RDR_STEP_MORE,
    RDR_STEP_NEWS,   /* more, and a chapter further */
    RDR_STEP_LATER,  /* interrupted by something urgent */
    RDR_STEP_ROOM,   /* out of memory: free some, or call with last set */
    RDR_STEP_MERGED, /* more, but every chapter still open has to be closed first */
    RDR_STEP_DONE
} rdr_step_t;

#define RDR_SHELF_DIR ".cartos/books/"
#define RDR_SHELF_PATH 48u
#define RDR_KEY 17u /* with its NUL */

typedef struct {
    rdr_shelf_cfg_t cfg;
    rdr_epub_t     *epub;
    char            key[17];
    atomic_uchar   *state;  /* of every chapter; any thread may look */
    atomic_uint     ready, failed, parts; /* parts of 10000, which is also the end of work that failed */
    uint64_t        converted; /* markup */
    uint32_t        last;   /* chapter read last: those after it come first */
    bool            yields; /* what is under way can be done again */
    bool            poor;   /* a chapter found no memory: not the last word */
    uint8_t         remade; /* chapters that were not on the card as written */
    bool            stuck;  /* the card does not take it: read from the archive instead */
    uint8_t        *buf;
    size_t          fill;
    uint64_t        fill_at;
    void           *out;    /* file being written */
    /* The chapter under way. */
    uint32_t        chapter; /* RDR_NONE */
    rdr_chapter_t  *from;
    ikc_reader_t    from_reader;
    uint32_t        at;
    /* All of them into one. */
    ikb_merger_t    merger;
    void           *book_file;
    uint64_t        book_size;
    ikb_reader_t    book;
    bool            merged;
    uint32_t        swept;  /* parts removed */
} rdr_shelf_t;

/* The name a book in this archive has on the shelf. */
void      rdr_shelf_key(const rdr_zip_t *zip, uint64_t size, char key[RDR_KEY]);
/* The book itself, however it is converted. */
uint64_t  rdr_book_id(const rdr_zip_t *zip, uint64_t size);
void      rdr_key_text(uint64_t hash, char key[RDR_KEY]);
/* The path of the finished book. */
size_t    rdr_shelf_book(const char *key, char path[RDR_SHELF_PATH]);
/* Removes the finished book, which turned out to be damaged. */
void      rdr_shelf_discard(const rdr_shelf_cfg_t *cfg, const char *key);
/* Parts that a loss of power left behind next to the finished book. */
void      rdr_shelf_sweep(const rdr_shelf_cfg_t *cfg, const char *key, uint32_t chapters);

/* Looks up what is there. Close also after a failure. */
ikb_err_t rdr_shelf_open(rdr_shelf_t *s, const rdr_shelf_cfg_t *cfg, const char *key, rdr_epub_t *epub,
                         rd_source_t *out);
void      rdr_shelf_close(rdr_shelf_t *s);
/* A little more of the work nobody waits for. */
rdr_step_t rdr_shelf_step(rdr_shelf_t *s, bool last);
/* Whether to stop reading now, with IKB_ERR_ABORTED. */
bool      rdr_shelf_yields(const rdr_shelf_t *s);
/* Where an entry of the contents leads, converting what it takes to know. */
ikb_err_t rdr_shelf_place(rdr_shelf_t *s, uint32_t toc, rdr_place_t *out);

/* This chapter was opened and turned out to be damaged. True if it is worth opening
 * once more. */
bool      rdr_shelf_doubt(rdr_shelf_t *s, uint32_t chapter);

#endif /* CARTOS_RDR_SHELF_H */
