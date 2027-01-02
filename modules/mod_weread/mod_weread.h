#ifndef CARTOS_MOD_WEREAD_H
#define CARTOS_MOD_WEREAD_H

/* weread v1 on libweread: the account, its shelf and its books, which the reader
 * gets from here chapter by chapter, and what other readers say, which is kept
 * beside each chapter, see wk_notes.c. Everything is in cartos/weread.
 *
 * One worker talks to the server and the card, one thing at a time: first what the
 * application waits for, then thoughts for the chapter being read, then a login
 * under way, then the download of the whole book. libweread has files of its own
 * through stdio, and takes its memory from the net interface. */
#include "cart_book.h"
#include "cart_file.h"
#include "cart_host.h"
#include "cart_store.h"
#include "cart_work.h"

#include "weread/weread.h"
#include "weread/weread_notes.h"

typedef struct mod_weread mod_weread_t;

typedef struct {
    const cart_sys_hal_t *sys;  /* heap and a lock of its own, copied */
    const wr_hal_t       *net;  /* copied; called from the worker */
    void                (*cancel)(void *ctx, bool on); /* ctx of net, any thread: requests end at once */
    const char           *base_url; /* NULL = the real one */
    const char           *root; /* what files has as its top, for stdio; borrowed */
    cart_file_api_t       files;
    cart_store_api_t      store;
    cart_notify_t         notify; /* asks for mod_weread_work() */
    /* A JPEG or PNG of a code as side x side shades of grey, side at most max.
     * Called from the worker. */
    bool                (*picture)(void *ctx, const uint8_t *data, size_t len, uint16_t max, uint8_t *grey, uint16_t *side);
    void                 *picture_ctx;
} mod_weread_cfg_t;

cart_err_t      mod_weread_create(const mod_weread_cfg_t *cfg, mod_weread_t **out);
/* The worker has ended. CART_ERR_BUSY while a book is open or a result in use. */
cart_err_t      mod_weread_destroy(mod_weread_t *m);
cart_service_t  mod_weread_service(mod_weread_t *m);
cart_book_api_t mod_weread_books(mod_weread_t *m);
/* Worker thread: does one thing. */
uint32_t        mod_weread_work(void *m);
/* Any thread: something is queued, running or downloading, or a code waits to be scanned. */
bool            mod_weread_busy(mod_weread_t *m);
/* Before the worker is stopped: whatever waits for the network ends. */
void            mod_weread_stop(mod_weread_t *m);

#endif /* CARTOS_MOD_WEREAD_H */
