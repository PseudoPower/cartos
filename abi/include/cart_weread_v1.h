#ifndef CARTOS_WEREAD_V1_H
#define CARTOS_WEREAD_V1_H

/* weread v1: the shelf of a WeRead account, its books chapter by chapter, and what
 * other readers have said about them. Read only: nothing is ever sent but requests.
 * For one application, and for as long as WeRead is not an application by itself.
 *
 *   GET_STATE     sync, (empty)  -> cart_weread_state_t                         92 B
 *   LOGIN         async, (empty) -> handle: surface with the code to scan with WeChat.
 *                 From then on login in the state tells what comes of it.
 *   CANCEL_LOGIN  sync, (empty)
 *   LOGOUT        async, (empty). What has been downloaded stays.
 *   REFRESH       async, (empty) -> payload books:u32: the shelf as it is now. It
 *                 gives way to whatever is asked for meanwhile and starts again.
 *   LIST          sync, offset:u32 limit:u16 reserved:u16                        8 B
 *                 -> count:u16 reserved:u16, then count items, last read first
 *                 item: flags:u8 percent:u8 id_len:u8 title_len:u8 author_len:u8,
 *                 then these three. No items at the end of the shelf, limit 0 is
 *                 CART_ERR_INVALID, no room for one item CART_ERR_OVERFLOW.
 *   OPEN          async, the id of a book -> payload chapters:u32
 *                 After that reader v1 opens it by the name "weread:" and the id. A
 *                 chapter that is not there makes its RENDER fail with
 *                 CART_ERR_NOT_FOUND: FETCH it and ask again.
 *   FETCH         async, chapter:u32, of the book opened last
 *   DOWNLOAD      sync, on:u32: all its chapters one after the other, until told
 *                 otherwise, another book is opened or the application ends
 *   SHOW_THOUGHTS sync, on:u32: whether the reader marks what others underlined.
 *                 Kept for the next time.
 *   THOUGHTS      async, handle:u32 from:u32 -> blob, payload count:u32 total:u32 next:u32
 *                 handle is that of a mark with CART_READER_SELECTION_OTHERS. next is
 *                 the from of the following page, 0 at the end.
 *   REPLIES       async, handle:u32 thought:u32 from:u32, likewise. thought counts from
 *                 0 in the order of THOUGHTS.
 *                 item: likes:u32 replies:u32 created:u32 author_len:u16 to_len:u16
 *                 text_len:u16 reserved:u16, then these three.                 20 B +
 *
 * Errors: CART_ERR_IO no connection, CART_ERR_DENIED not logged in (any more),
 * CART_ERR_QUOTA not paid for, CART_ERR_NOT_FOUND no such thing, or no longer sold,
 * CART_ERR_VERSION a kind of book this cannot open, CART_ERR_FAULT an answer or a
 * file that makes no sense, CART_ERR_STALE another request of the kind came after it.
 *
 * CART_EV_SERVICE, arg0 = cart_weread_news_t: the state has changed, or in the
 * chapter arg1 of the open book what others underlined, so draw its pages again. */
#include "cart_abi_wire.h"

#define CART_WEREAD_SERVICE "weread"
#define CART_WEREAD_VERSION 1u

enum {
    CART_WEREAD_OP_GET_STATE = 1, CART_WEREAD_OP_LOGIN = 2, CART_WEREAD_OP_CANCEL_LOGIN = 3, CART_WEREAD_OP_LOGOUT = 4,
    CART_WEREAD_OP_REFRESH = 5, CART_WEREAD_OP_LIST = 6, CART_WEREAD_OP_OPEN = 7, CART_WEREAD_OP_FETCH = 8,
    CART_WEREAD_OP_DOWNLOAD = 9, CART_WEREAD_OP_SHOW_THOUGHTS = 10, CART_WEREAD_OP_THOUGHTS = 11, CART_WEREAD_OP_REPLIES = 12
};

typedef enum { CART_WEREAD_NEWS_STATE = 1, CART_WEREAD_NEWS_MARKS = 2 } cart_weread_news_t;

typedef enum {
    CART_WEREAD_STARTING = 0, /* nothing known yet */
    CART_WEREAD_OUT      = 1,
    CART_WEREAD_CODE     = 2, /* a code is there to be scanned */
    CART_WEREAD_SCANNED  = 3, /* and has been: to be confirmed on the phone */
    CART_WEREAD_IN       = 4,
    CART_WEREAD_TOO_LATE = 5, /* the code does not work any more */
    CART_WEREAD_REFUSED  = 6, /* on the phone */
    CART_WEREAD_FAILED   = 7  /* no connection, or an answer that makes no sense */
} cart_weread_login_t;

enum {
    CART_WEREAD_EXPIRED     = 1u << 0, /* in, but the server wants a new login */
    CART_WEREAD_DOWNLOADING = 1u << 1,
    CART_WEREAD_THOUGHTS    = 1u << 2, /* are shown */
    CART_WEREAD_CONTENTS    = 1u << 3  /* OPEN is asking the server for the chapters */
};

#define CART_WEREAD_ID_MAX      63u
#define CART_WEREAD_NAME_FIELD  64u
#define CART_WEREAD_STATE_SIZE  92u
#define CART_WEREAD_LIST_SIZE   8u
#define CART_WEREAD_HEAD_SIZE   4u
#define CART_WEREAD_ITEM_HEAD   5u
#define CART_WEREAD_ITEM_MAX    (CART_WEREAD_ITEM_HEAD + CART_WEREAD_ID_MAX + 2u * 255u)
#define CART_WEREAD_PAGE_SIZE   12u
#define CART_WEREAD_THOUGHT_HEAD 20u
#define CART_WEREAD_PAGE        10u   /* thoughts or replies in one blob, at most */
#define CART_WEREAD_WORDS_MAX   4096u /* of one of them; longer ones are cut */

typedef struct {
    cart_weread_login_t login;
    uint32_t            flags;
    uint32_t            books;    /* on the shelf */
    uint32_t            chapters; /* of the book opened last, 0 = none */
    uint32_t            ready;    /* of these are there */
    uint32_t            failed;   /* could not be downloaded */
    cart_err_t          err;      /* why the last of them failed, or downloading stopped */
    char                name[CART_WEREAD_NAME_FIELD]; /* of the account */
} cart_weread_state_t;

enum { CART_WEREAD_BOOK_READABLE = 1u << 0 }; /* not a kind this cannot open */

typedef struct {
    uint8_t     flags, percent; /* read */
    uint8_t     id_len, title_len, author_len;
    const char *id, *title, *author; /* inside the response, not terminated */
} cart_weread_item_t;

typedef struct {
    uint32_t likes, replies;
    uint32_t created; /* Unix seconds, 0 = not known */
    uint16_t author_len, to_len, text_len; /* to: whom it answers */
} cart_weread_thought_t;

typedef struct { uint32_t count, total, next; } cart_weread_page_t;

static inline void cart_weread_state_encode(cart_wr_t *w, const cart_weread_state_t *s)
{
    cart_wr_u32(w, (uint32_t)s->login);
    cart_wr_u32(w, s->flags);
    cart_wr_u32(w, s->books);
    cart_wr_u32(w, s->chapters);
    cart_wr_u32(w, s->ready);
    cart_wr_u32(w, s->failed);
    cart_wr_i32(w, (int32_t)s->err);
    cart_wr_str(w, s->name, sizeof(s->name));
}

static inline bool cart_weread_state_decode(const uint8_t *buf, size_t len, cart_weread_state_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    const uint32_t login = cart_rd_u32(&r);
    out->login = (cart_weread_login_t)login;
    out->flags = cart_rd_u32(&r);
    out->books = cart_rd_u32(&r);
    out->chapters = cart_rd_u32(&r);
    out->ready = cart_rd_u32(&r);
    out->failed = cart_rd_u32(&r);
    out->err = (cart_err_t)cart_rd_i32(&r);
    cart_rd_str(&r, out->name, sizeof(out->name));
    return cart_rd_done(&r) && login <= (uint32_t)CART_WEREAD_FAILED;
}

static inline void cart_weread_list_encode(cart_wr_t *w, uint32_t offset, uint16_t limit)
{
    cart_wr_u32(w, offset);
    cart_wr_u16(w, limit);
    cart_wr_u16(w, 0u);
}

static inline bool cart_weread_list_decode(const uint8_t *buf, size_t len, uint32_t *offset, uint16_t *limit)
{
    cart_rd_t r = cart_rd_init(buf, len);
    *offset = cart_rd_u32(&r);
    *limit = cart_rd_u16(&r);
    cart_rd_zero(&r, 2u);
    return cart_rd_done(&r) && *limit != 0u;
}

static inline bool cart_weread_head_decode(cart_rd_t *r, uint16_t *count)
{
    *count = cart_rd_u16(r);
    cart_rd_zero(r, 2u);
    return !r->bad;
}

static inline void cart_weread_item_encode(cart_wr_t *w, const cart_weread_item_t *i)
{
    cart_wr_u8(w, i->flags);
    cart_wr_u8(w, i->percent);
    cart_wr_u8(w, i->id_len);
    cart_wr_u8(w, i->title_len);
    cart_wr_u8(w, i->author_len);
    cart_wr_bytes(w, i->id, i->id_len);
    cart_wr_bytes(w, i->title, i->title_len);
    cart_wr_bytes(w, i->author, i->author_len);
}

static inline bool cart_weread_item_decode(cart_rd_t *r, cart_weread_item_t *out)
{
    out->flags = cart_rd_u8(r);
    out->percent = cart_rd_u8(r);
    out->id_len = cart_rd_u8(r);
    out->title_len = cart_rd_u8(r);
    out->author_len = cart_rd_u8(r);
    out->id = (const char *)cart_rd_take(r, out->id_len);
    out->title = (const char *)cart_rd_take(r, out->title_len);
    out->author = (const char *)cart_rd_take(r, out->author_len);
    return !r->bad && out->id_len != 0u && out->id_len <= CART_WEREAD_ID_MAX &&
           cart_utf8_valid((const uint8_t *)out->id, out->id_len) &&
           cart_utf8_valid((const uint8_t *)out->title, out->title_len) &&
           cart_utf8_valid((const uint8_t *)out->author, out->author_len);
}

static inline void cart_weread_page_encode(cart_wr_t *w, const cart_weread_page_t *p)
{
    cart_wr_u32(w, p->count);
    cart_wr_u32(w, p->total);
    cart_wr_u32(w, p->next);
}

static inline bool cart_weread_page_decode(const uint8_t *buf, size_t len, cart_weread_page_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->count = cart_rd_u32(&r);
    out->total = cart_rd_u32(&r);
    out->next = cart_rd_u32(&r);
    return cart_rd_done(&r) && out->count <= CART_WEREAD_PAGE;
}

/* The head only; author, to and text follow in the blob. */
static inline void cart_weread_thought_encode(cart_wr_t *w, const cart_weread_thought_t *t)
{
    cart_wr_u32(w, t->likes);
    cart_wr_u32(w, t->replies);
    cart_wr_u32(w, t->created);
    cart_wr_u16(w, t->author_len);
    cart_wr_u16(w, t->to_len);
    cart_wr_u16(w, t->text_len);
    cart_wr_u16(w, 0u);
}

static inline bool cart_weread_thought_decode(const uint8_t *buf, size_t len, cart_weread_thought_t *out)
{
    cart_rd_t r = cart_rd_init(buf, len);
    out->likes = cart_rd_u32(&r);
    out->replies = cart_rd_u32(&r);
    out->created = cart_rd_u32(&r);
    out->author_len = cart_rd_u16(&r);
    out->to_len = cart_rd_u16(&r);
    out->text_len = cart_rd_u16(&r);
    cart_rd_zero(&r, 2u);
    return cart_rd_done(&r) && out->text_len <= CART_WEREAD_WORDS_MAX;
}

static inline bool cart_weread_news_decode(const cart_event_t *ev, uint16_t svc_id, cart_weread_news_t *out, uint32_t *chapter)
{
    *out = (cart_weread_news_t)ev->arg0;
    *chapter = (uint32_t)ev->arg1;
    return ev->type == CART_EV_SERVICE && ev->source_svc_id == svc_id &&
           (ev->arg0 == CART_WEREAD_NEWS_STATE || ev->arg0 == CART_WEREAD_NEWS_MARKS);
}

#endif /* CARTOS_WEREAD_V1_H */
