#ifndef CARTOS_STUB_READER_H
#define CARTOS_STUB_READER_H

/* reader double: a book of 3 chapters, each of 3 pages of 100 bytes, whose
 * every page is the T16 fixture. Jobs wait until the test runs them, on any
 * thread. Inputs are copied, documents pinned and every byte has a ticket. */
#include "cart_reader_v1.h"
#include "hl_env.h"

#include <stdatomic.h>

#define STUB_READER_CHAPTERS 3u
#define STUB_READER_PAGES    3u
#define STUB_READER_CHARS    100u
#define STUB_READER_JOBS     8u

typedef struct stub_reader_doc stub_reader_doc_t;

typedef struct {
    uint16_t           op;
    uint32_t           req_id;
    cart_mem_account_t account;
    stub_reader_doc_t *doc;   /* one reference, NULL for OPEN */
    uint8_t           *input; /* private copy of the request */
    size_t             input_len;
    cart_mem_ticket_t  input_ticket;
    size_t             result_bytes;
    cart_mem_ticket_t  result_ticket; /* 0 when the operation returns no object */
} stub_reader_job_t;

typedef struct {
    cart_service_t    svc;
    hl_env_t         *env;
    pthread_mutex_t   mu; /* queue and the mutable part of documents */
    stub_reader_job_t job[STUB_READER_JOBS];
    uint32_t          queued;
    atomic_uint       pages_made;
    atomic_uint       pages_freed;
    atomic_uint       docs_live;
    atomic_uint       prefetches;
    uint16_t          last_width;
    uint16_t          last_height;
} stub_reader_t;

/* Any version may be registered; only the number differs. */
void stub_reader_init(stub_reader_t *s, hl_env_t *env, uint16_t version);
void stub_reader_deinit(stub_reader_t *s);

/* Completes the oldest job. False if there is none. */
bool stub_reader_run_one(stub_reader_t *s);

/* A page with one reference, charged to `ticket`; released by its last reader.
 * NULL if out of memory, the ticket then stays with the caller. */
cart_surface_desc_t *stub_reader_page(stub_reader_t *s, cart_pixel_fmt_t fmt,
                                      cart_refresh_hint_t hint, cart_mem_ticket_t ticket);
size_t stub_reader_page_bytes(void);
void   stub_reader_page_dtor(void *ptr, void *ctx);

#endif
