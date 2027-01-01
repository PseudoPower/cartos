#ifndef CARTOS_TYPES_INTERNAL_H
#define CARTOS_TYPES_INTERNAL_H

/* Freestanding-safe private Core types (no libc headers required). */
#include "cart_host.h"
#include "cart_mem_internal.h"

#define CART_DEFAULT_HANDLE_CAP 256u
#define CART_DEFAULT_EVENT_CAP   64u
#define CART_DEFAULT_ASYNC_CAP   16u
#define CART_MAX_HANDLE_CAP   65535u
#define CART_HANDLE_FREE_NONE UINT16_MAX

typedef struct {
    uint32_t       id;  /* 0 means empty */
    const uint8_t *buf; /* borrowed only after body READY */
} cart_load_ref_t;

/* Absolute wall limit and cumulative step time for ONE event, across pumps.
 * For PAUSE use its own wall limit and set exec_limit_us to zero. */
typedef struct {
    uint64_t wall_deadline_us;
    uint64_t exec_limit_us;
    uint64_t exec_used_us;
} cart_event_clock_t;

/* Only for a regular dispatch opportunity. Update last on actual dispatch,
 * never on a continuation, idle pump or lifecycle event. */
typedef enum { CART_PICK_NONE, CART_PICK_FIFO, CART_PICK_READY } cart_pick_t;

typedef struct {
    void               *ptr;
    cart_handle_dtor_fn dtor;
    void               *dtor_ctx;
    uint16_t            gen;
    uint16_t            type_id;
    uint16_t            next_free;
    uint8_t             scope;
    uint8_t             used;
} cart_handle_entry_t;

typedef enum {
    CART_ASYNC_FREE     = 0,
    CART_ASYNC_INFLIGHT = 1,
    CART_ASYNC_READY    = 2
} cart_async_state_t;

typedef struct {
    uint32_t              app_gen;
    uint32_t              req_id;
    uint16_t              source_svc;
    uint8_t               state;
    uint8_t               payload_len;
    cart_err_t            status;
    cart_async_resource_t resource;
    uint8_t               payload[CART_EVENT_INLINE_MAX];
} cart_async_slot_t;

typedef enum {
    CART_STATE_IDLE           = 0,
    CART_STATE_PAUSING        = 1,
    CART_STATE_PAUSING_SLICE  = 2,
    CART_STATE_LOADING        = 3,
    CART_STATE_STARTING       = 4,
    CART_STATE_STARTING_SLICE = 5,
    CART_STATE_RUNNING        = 6,
    CART_STATE_RUNNING_SLICE  = 7,
    CART_STATE_STOPPED        = 8
} cart_lifecycle_state_t;

typedef struct {
    char                app_id[CART_APP_ID_MAX];
    uint8_t             args[CART_LAUNCH_ARGS_MAX];
    uint16_t            args_len;
    bool                from_guest;
    bool                is_fallback;
    uint32_t            requester_gen;
    cart_resource_req_t resources;
    cart_load_ref_t     load;
} cart_target_t;

struct cart_host {
    cart_host_cfg_t cfg;
    char            home_id[CART_APP_ID_MAX];
    char            fallback_id[CART_APP_ID_MAX];

    const cart_service_t *services[CART_SERVICE_CAP];
    uint16_t              service_count;

    cart_mem_ledger_t ledger;

    cart_handle_entry_t *handles;
    uint32_t             handle_cap;
    uint32_t             handle_used;
    uint32_t             handle_peak;
    uint16_t             handle_free_head;

    cart_event_t *events;
    uint32_t      event_cap;
    uint32_t      event_head;
    uint32_t      event_count;
    uint32_t      event_peak;

    cart_async_slot_t *async_slots;
    uint32_t           async_cap;
    uint32_t           async_used;
    uint32_t           async_peak;
    uint32_t           async_cursor;
    uint32_t           next_req_id;

    /* Single reusable manifest scratch (888 B): never put on pump stack. */
    cart_manifest_t       inspect_manifest;
    cart_preflight_diag_t last_preflight_diag;
    cart_event_t          launch_fail_slot;
    cart_event_t          cur_event; /* written only at actual dispatch */
    cart_handle_t         ready_mat_handle; /* materialized READY handle awaiting dispatch */
    uint32_t              ready_mat_idx;
    uint16_t              ready_mat_type;

    cart_target_t cand;
    cart_target_t pending;
    cart_target_t loading;
    cart_target_t active;

    cart_guest_ops_t   guest_ops;
    cart_event_clock_t event_clock;
    uint32_t           pause_insns_left;

    uint32_t           next_load_id;
    uint32_t           next_app_gen;
    uint32_t           live_app_gen; /* protected by sys.lock_fn */
    uint32_t           active_grant_bytes;

    cart_lifecycle_state_t state;
    cart_stop_reason_t     stop_reason;
    cart_pick_t            last_pick;
    bool                   active_loaded;
    bool                   cand_polled;
    bool                   load_polled;
    bool                   single_app_started;
    bool                   ui_dirty;
    bool                   shutting_down; /* protected by sys.lock_fn */
};

#endif /* CARTOS_TYPES_INTERNAL_H */
