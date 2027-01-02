#ifndef CARTOS_PRETEND_WEREAD_H
#define CARTOS_PRETEND_WEREAD_H

/* A WeRead server in memory, for scripts and tests: an account whose code is
 * scanned and confirmed by itself, and a shelf of made up books with underlines,
 * thoughts and replies. Nothing leaves the process.
 *
 *   "1001" 渡口夜话, EPUB, 4 chapters, the last to be paid for, read up to chapter 1.
 *          Chapter 0 has an underline with 23 thoughts, the first of them about a part
 *          of it, and one with a single one.
 *   "1002" The Ferry, EPUB in English, 2 chapters
 *   "1003" 河边笔记, plain text, 2 chapters
 *   "1004" a PDF, which cannot be opened */
#include "weread/weread_hal.h"

#include <stdatomic.h>

enum { PRETEND_LOGIN = 0, PRETEND_SHELF, PRETEND_CATALOG, PRETEND_CHAPTER, PRETEND_UNDERLINES, PRETEND_THOUGHTS,
       PRETEND_REPLIES, PRETEND_KINDS };

typedef struct {
    atomic_bool cancelled;
    bool        offline;   /* no request gets an answer */
    bool        expired;   /* the token is not valid until it has been renewed */
    bool        banned;    /* and that fails too */
    bool        garbage;   /* answers make no sense */
    bool        refuse;    /* on the phone */
    bool        fewer;     /* the underline with 23 thoughts is gone */
    bool        more;      /* the shelf counts a chapter that the book does not have */
    bool        moved;     /* that underline came with a place a few characters off */
    uint32_t    replies;   /* to the second thought */
    uint32_t    polls;     /* since the code was made */
    uint32_t    asked[PRETEND_KINDS]; /* requests of each kind */
    int64_t     now_ms;    /* 0 = the real clock */
    struct { char key[40], value[400]; } kv[16];
} pretend_weread_t;

void     pretend_weread_init(pretend_weread_t *p);
wr_hal_t pretend_weread_net(pretend_weread_t *p); /* without memory of its own */
void     pretend_weread_cancel(void *p, bool on);

#endif /* CARTOS_PRETEND_WEREAD_H */
