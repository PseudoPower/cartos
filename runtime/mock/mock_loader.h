#ifndef CARTOS_MOCK_LOADER_H
#define CARTOS_MOCK_LOADER_H

#include "cart_host.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MOCK_LOADER_MAX_APPS   16u
#define MOCK_LOADER_MAX_ACTIVE 16u
#define MOCK_LOADER_MAX_LOG    64u

typedef struct {
    char            reg_id[CART_APP_ID_MAX];
    cart_manifest_t manifest;
    bool            is_xip;
    const uint8_t  *image;
    size_t          image_len;
    cart_err_t      begin_inspect_err;
    cart_err_t      inspect_err;
    cart_err_t      begin_body_err;
    cart_err_t      body_err;
    uint32_t        inspect_delay_polls; /* poll_inspect returns PENDING this many times */
    uint32_t        body_delay_polls;    /* poll_load_body returns PENDING this many times */
    uint64_t        inspect_delay_us;    /* time-based delay using optional clock */
    uint64_t        body_delay_us;
} mock_app_entry_t;

typedef struct {
    uint32_t       load_id;
    int            app_idx;
    bool           in_use;
    bool           body_started;
    bool           body_delivered;
    uint32_t       inspect_polls;
    uint32_t       body_polls;
    uint64_t       inspect_start_us;
    uint64_t       body_start_us;
    const uint8_t *delivered_buf;
} mock_load_slot_t;

typedef struct {
    uint32_t       load_id;
    char           app_id[CART_APP_ID_MAX];
    const uint8_t *buf;
    bool           body_was_started;
} mock_release_rec_t;

typedef struct {
    mock_app_entry_t   apps[MOCK_LOADER_MAX_APPS];
    uint32_t           app_count;

    mock_load_slot_t   slots[MOCK_LOADER_MAX_ACTIVE];
    mock_release_rec_t releases[MOCK_LOADER_MAX_LOG];
    uint32_t           release_count;

    uint32_t           begin_inspect_calls;
    uint32_t           begin_body_calls;
    uint32_t           double_release_errors;
    uint32_t           bad_buf_errors;
    uint32_t           id_reuse_errors;

    /* Optional monotonic clock for time-based slow loading tests */
    uint64_t (*now_us)(void *ctx);
    void      *clock_ctx;
} mock_loader_t;

void              mock_loader_init(mock_loader_t *l, uint64_t (*now_us)(void *), void *clock_ctx);
mock_app_entry_t *mock_loader_add_app(mock_loader_t *l,
                                      const char *reg_id,
                                      const uint8_t *image,
                                      size_t image_len,
                                      bool is_xip);
mock_app_entry_t *mock_loader_find_app(mock_loader_t *l, const char *reg_id);
uint32_t          mock_loader_live_count(const mock_loader_t *l);
cart_app_loader_t mock_loader_interface(mock_loader_t *l);

#ifdef __cplusplus
}
#endif

#endif /* CARTOS_MOCK_LOADER_H */
