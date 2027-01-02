#ifndef CARTOS_WK_PRIV_H
#define CARTOS_WK_PRIV_H

#include "cart_weread_v1.h"
#include "mod_weread.h"

#include <stdatomic.h>

/* ---- Memory ---- */

/* Makes room for need items, keeping those there. */
bool wk_grow(const cart_sys_hal_t *sys, void **p, uint32_t *cap, uint32_t need, size_t each);

/* ---- A book ---- */

/* A mark's handle: the chapter above, the place in the list of ranges + 1 below. */
#define WK_MARK_BITS   12u
#define WK_MARKS_MAX   2000u
#define WK_CHAPTERS    (1u << (32u - WK_MARK_BITS))
#define WK_MARK(chapter, i) ((uint32_t)(chapter) << WK_MARK_BITS | ((uint32_t)(i) + 1u))

typedef struct {
    atomic_uint      users;
    uint32_t         count;
    cart_book_mark_t mark[];
} wk_marks_t;

enum { WK_UNASKED = 0, WK_WANTED = 1, WK_LOADED = 2, WK_FAILED = 3 }; /* thoughts of a chapter */

typedef struct {
    uint32_t    uid, words;
    uint32_t    title;  /* in titles */
    uint16_t    level;
    atomic_uint size;   /* of its text + 1, 0 = not there */
    uint8_t     notes;  /* under the lock */
    bool        failed; /* worker */
} wk_chapter_t;

#define WK_KEPT 4u /* chapters whose marks are in memory */

typedef struct {
    atomic_uint   users;
    mod_weread_t *m;
    char          id[CART_WEREAD_ID_MAX + 1u];
    char          name[CART_BOOK_ID];   /* "weread:id:version" */
    char          dir[CART_BOOK_PATH];  /* of its chapters, for files */
    bool          txt, english;
    uint32_t      count, chapter, offset;
    uint32_t      contents;             /* worker: chapters the shelf said there are when they were asked for */
    bool          unsaved;              /* worker: the list of chapters that are there */
    atomic_uint   rev;
    wr_book_t     info;                 /* worker */
    char         *titles;
    wk_chapter_t *ch;
    struct {                            /* under the lock */
        uint32_t    chapter;            /* + 1, 0 = empty */
        uint32_t    size, crc;
        wk_marks_t *marks;
    } kept[WK_KEPT];
    uint32_t      next;                 /* of these to give up */
} wk_book_t;

/* ---- wk_ready.c: which chapters are there, so that not every file is opened to
 * find out; worker ---- */

/* Sets the sizes of those in the list. Without one there are none. */
void wk_ready_load(wk_book_t *b, const cart_sys_hal_t *sys, const mod_weread_cfg_t *cfg);
void wk_ready_save(wk_book_t *b, const cart_sys_hal_t *sys, const mod_weread_cfg_t *cfg);
/* A file of the list may have been removed or damaged since. Any thread. */
bool wk_ready_check(const mod_weread_cfg_t *cfg, const char *path, size_t len, uint32_t uid, uint64_t *size);

/* For files, without the top. ending: "ikc" or "ikt". Returns the length. */
size_t wk_chapter_path(const wk_book_t *b, uint32_t chapter, const char *ending, char out[CART_BOOK_PATH]);

/* ---- wk_notes.c: one .ikt, worker ---- */

typedef struct {
    int32_t  start, end;   /* as the server counts */
    uint32_t from, length; /* in the text */
    uint8_t  place;        /* 0 not found, 1 counted, 2 the words are the same */
    uint32_t people, total, next;
    uint64_t sync, fetched; /* 0 = its thoughts have not been asked for */
} wk_range_t;

typedef struct {
    const cart_sys_hal_t *sys;
    const wk_book_t *book;   /* NULL = nothing loaded */
    uint32_t         chapter;
    uint32_t         size, crc; /* of the text the places are for */
    uint64_t         fetched;
    wk_range_t      *range;
    uint32_t         ranges, range_cap;
    uint8_t         *body;   /* records of thoughts and replies */
    uint32_t         len, body_cap;
} wk_notes_t;

/* A thought or a reply, pointing into the body. */
typedef struct {
    uint8_t     type;      /* 3 or 4 */
    uint32_t    at, bytes; /* of the record, with its size */
    int32_t     start, end;
    uint32_t    likes, total, next;
    uint64_t    created, fetched;
    const char *id, *reply, *author, *to, *text, *quote;
    uint16_t    id_len, reply_len, author_len, to_len, text_len, quote_len;
} wk_record_t;

void       wk_notes_clear(wk_notes_t *n);
/* CART_ERR_NOT_FOUND: nothing was kept, and n is empty but for book and chapter. */
cart_err_t wk_notes_load(wk_notes_t *n, const mod_weread_cfg_t *cfg, const wk_book_t *b, uint32_t chapter);
cart_err_t wk_notes_save(const wk_notes_t *n, const mod_weread_cfg_t *cfg);
/* *at: 0 to begin. */
bool       wk_notes_next(const wk_notes_t *n, uint32_t *at, wk_record_t *out);
bool       wk_notes_add(wk_notes_t *n, const wk_record_t *r);
/* Puts r, which may point into it, in place of the record at. */
bool       wk_notes_replace(wk_notes_t *n, uint32_t at, const wk_record_t *r);
/* Thoughts about this range that begin before end, and the replies to them. */
void       wk_notes_drop(wk_notes_t *n, const wk_range_t *about, uint32_t end);
void       wk_notes_drop_replies(wk_notes_t *n, const char *id, uint16_t id_len, uint32_t end);
/* So that the file stays small: replies, then thoughts, of other ranges than this. */
void       wk_notes_trim(wk_notes_t *n, const wk_range_t *keep);
/* Looks for the words in the text. True if the place is another one now. */
bool       wk_range_check(wk_range_t *r, const char *text, uint32_t size, const char *quote, uint32_t len);

#endif /* CARTOS_WK_PRIV_H */
