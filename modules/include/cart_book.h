#ifndef CARTOS_BOOK_H
#define CARTOS_BOOK_H

/* Books that another module brings, chapter by chapter, for the reader. A chapter
 * is an .ikc, or part of a file, in the place the reader has its files from.
 * Everything is called from the reader's worker and must not wait for a network. */
#include "cart_abi_types.h"

#define CART_BOOK_PATH  256u
#define CART_BOOK_ID    96u
#define CART_BOOK_TITLE 64u /* of a chapter */
#define CART_BOOK_NAME  129u

typedef struct {
    char     id[CART_BOOK_ID]; /* "source:book:version": place and marks are kept under it */
    char     title[CART_BOOK_NAME];
    uint32_t chapters;
    bool     english;
    uint32_t chapter, offset;  /* where to begin if the reader does not know better */
} cart_book_t;

typedef struct {
    char     title[CART_BOOK_TITLE];
    uint32_t uid;
    uint32_t size;  /* of its text, as good as known: for shares of the book */
    uint16_t level; /* from 0 */
    bool     there;
} cart_book_chapter_t;

typedef struct {
    char     path[CART_BOOK_PATH];
    uint64_t offset;
    uint32_t size;
} cart_book_part_t;

/* Drawn as a fine dotted line. A tap on it gives handle back, which is not 0. */
typedef struct {
    uint32_t offset, length;
    uint32_t handle;
} cart_book_mark_t;

typedef struct {
    void *ctx;
    /* name is what follows the colon of "weread:name". DENIED for another application. */
    cart_err_t (*open)(void *ctx, uint32_t app_gen, const char *name, size_t len, cart_book_t *info, void **book);
    void       (*close)(void *ctx, void *book);
    void       (*chapter)(void *ctx, void *book, uint32_t chapter, cart_book_chapter_t *out);
    /* NOT_FOUND while it is not there. */
    cart_err_t (*part)(void *ctx, void *book, uint32_t chapter, cart_book_part_t *out);
    /* For exactly this text. Returns how many, which may be more than cap. */
    uint32_t   (*marks)(void *ctx, void *book, uint32_t chapter, uint32_t text_size, uint32_t text_crc,
                        cart_book_mark_t *out, uint32_t cap);
    /* Changes whenever marks() may say something else. */
    uint32_t   (*rev)(void *ctx, void *book);
} cart_book_api_t;

#endif /* CARTOS_BOOK_H */
