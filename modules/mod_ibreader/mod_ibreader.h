#ifndef CARTOS_MOD_IBREADER_H
#define CARTOS_MOD_IBREADER_H

/* reader v1 on ibreader: .ikb books from files or blobs, and EPUBs, which are
 * converted while they are open. With a store the result is kept, see
 * rdr_shelf.h; without, chapters are converted each time they are shown. There it
 * also keeps the place where each book was left, see rdr_place.c, and marks and
 * notes, see rdr_marks.c, and looks words up, see rdr_dict.c: a dictionary on the
 * card takes about 2.6 MB of the heap while a book is open that needs it.
 *
 * One worker lays out and draws; the main thread only checks, charges and
 * queues. Every document has one fixed budget for whatever ibreader allocates.
 * Pages are charged one by one and live until their last reader lets go. */
#include "cart_book.h"
#include "cart_file.h"
#include "cart_font.h"
#include "cart_host.h"
#include "cart_dir.h"
#include "cart_store.h"
#include "cart_work.h"

typedef struct mod_ibreader mod_ibreader_t;

typedef struct {
    const cart_sys_hal_t *sys;   /* heap and a lock of its own, copied */
    cart_file_api_t       files; /* open may be NULL: blobs only */
    cart_store_api_t      store; /* both may be empty; in the same place as files */
    cart_dir_api_t        dirs;  /* called from the worker */
    cart_book_api_t       books; /* may be empty; for names with a colon */
    cart_font_t          *font;  /* shared; NULL draws everything with ibreader's built-in
                                    bitmaps, which look the same everywhere */
    bool                  two_tone; /* paper: letters without shades, which look pale there */
    cart_notify_t         notify; /* asks for mod_ibreader_work() */
    uint64_t            (*unix_s)(void); /* any thread; 0 = not known, as without it */
    void                (*random)(uint8_t *out, size_t n); /* worker; without it nothing is marked */
    uint8_t               device_id[16]; /* random, and always the same; all 0 = none */
    uint32_t              doc_bytes; /* budget of a document: indexes, one chapter with its
                                        layout, twice that while changing chapters if it
                                        fits, and image decoding. At least 128 KiB */
} mod_ibreader_cfg_t;

cart_err_t     mod_ibreader_create(const mod_ibreader_cfg_t *cfg, mod_ibreader_t **out);
/* CART_ERR_BUSY while a document or page is still alive. */
cart_err_t     mod_ibreader_destroy(mod_ibreader_t *m);
cart_service_t mod_ibreader_service(mod_ibreader_t *m);
/* Worker thread: does one job. CART_WORK_NOW if more wait, else CART_WORK_IDLE. */
uint32_t       mod_ibreader_work(void *m);
/* Any thread. Until it is called with false, nothing but jobs is worked on, and what
 * is under way ends soon: for a host about to pause the worker. Writes down the
 * place in the book first. */
void           mod_ibreader_hold(mod_ibreader_t *m, bool on);
/* Any thread: something is queued, running, being converted or about to be written. */
bool           mod_ibreader_busy(mod_ibreader_t *m);

/* Any thread: the middle of a JPEG or PNG in shades of grey, side x side, which is at
 * most max; larger ones are made smaller. grey has room for max x max. */
bool           mod_ibreader_picture(void *m, const uint8_t *data, size_t len, uint16_t max, uint8_t *grey, uint16_t *side);

#endif /* CARTOS_MOD_IBREADER_H */
