#ifndef CARTOS_ABI_TYPES_H
#define CARTOS_ABI_TYPES_H

/* Types shared by CartOS Core and cartridges. Plain C11 definitions only:
 * cart_host.h includes this file, and Guest code sees nothing else of Core. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    CART_OK            =  0,
    CART_ERR_INVALID   = -1,
    CART_ERR_NOMEM     = -2,
    CART_ERR_NOT_FOUND = -3,
    CART_ERR_BUSY      = -4,
    CART_ERR_DENIED    = -5,
    CART_ERR_OVERFLOW  = -6,
    CART_ERR_IO        = -7,
    CART_ERR_VERSION   = -8,
    CART_ERR_STALE     = -9,  /* app_gen mismatch, cancelled, or duplicate completion */
    CART_ERR_FAULT     = -10,
    CART_ERR_QUOTA     = -11  /* policy limit, distinct from allocator failure */
} cart_err_t;

/* Generational handle: upper 16 bits = generation (non-zero), lower 16 = slot. */
typedef uint32_t cart_handle_t;
#define CART_HANDLE_INVALID ((cart_handle_t)0u)

/* Every handle type in use, built-in or domain. Domain types start at
 * CART_TYPE_USER and are registered here so that modules never collide. */
enum {
    CART_TYPE_NONE    = 0,
    CART_TYPE_SURFACE = 1, /* cart_surface_desc_t: engine -> UI zero-copy frame */
    CART_TYPE_BLOB    = 2, /* cart_blob_desc_t: host read-only buffer for blob_read */
    CART_TYPE_USER    = 0x0100,
    CART_TYPE_READER_DOC = CART_TYPE_USER /* reader v1 document session */
};

/* Zero-copy data plane shared between any rendering engine and UI backend. */
typedef enum {
    CART_PIX_I1       = 1, /* MSB first, 0 black, 1 white */
    CART_PIX_I4       = 2, /* even x in high nibble, 0 black .. 15 white */
    CART_PIX_L8       = 3, /* 8-bit grayscale */
    CART_PIX_RGB565   = 4, /* 16-bit color (LCD / OLED / desktop) */
    CART_PIX_RGBA8888 = 5  /* 32-bit color with alpha (Linux / desktop) */
} cart_pixel_fmt_t;

/* Packed rows, excluding any stride padding. Zero for an unknown format. */
static inline size_t cart_pixel_row_bytes(uint16_t width, cart_pixel_fmt_t fmt)
{
    switch (fmt) {
    case CART_PIX_I1:       return ((size_t)width + 7u) / 8u;
    case CART_PIX_I4:       return ((size_t)width + 1u) / 2u;
    case CART_PIX_L8:       return width;
    case CART_PIX_RGB565:   return (size_t)width * 2u;
    case CART_PIX_RGBA8888: return (size_t)width * 4u;
    default: return 0u;
    }
}

/* Display-agnostic refresh semantics:
 *   - E-Ink backends map this to waveform policy (A2/DU, GC16/GL16, full clear).
 *   - OLED/LCD backends map this to frame pacing / power mode or ignore. */
typedef enum {
    CART_REFRESH_AUTO    = 0,
    CART_REFRESH_FAST    = 1, /* prioritize low latency / partial mono update */
    CART_REFRESH_QUALITY = 2, /* prioritize visual fidelity / full grayscale */
    CART_REFRESH_FULL    = 3  /* full redraw / ghosting clear */
} cart_refresh_hint_t;

#define CART_APP_ID_MAX       32u /* including NUL terminator */
#define CART_SVC_NAME_MAX     24u /* including NUL terminator */
#define CART_APP_NAME_MAX     48u /* UTF-8 display name, including NUL terminator */
#define CART_EVENT_INLINE_MAX 64u
#define CART_LAUNCH_ARGS_MAX  CART_EVENT_INLINE_MAX

typedef enum {
    CART_PF_OK               = 0,
    CART_PF_LOAD_ERROR       = 1, /* missing image, IO error, corrupt manifest */
    CART_PF_MANIFEST_INVALID = 2, /* bad fields, id mismatch, req/opt overlap */
    CART_PF_ABI_MISMATCH     = 3,
    CART_PF_ARCH_MISMATCH    = 4,
    CART_PF_RAM_EXCEEDED     = 5,
    CART_PF_IMAGE_EXCEEDED   = 6,
    CART_PF_SVC_MISSING      = 7,
    CART_PF_SVC_VER_MISMATCH = 8,
    CART_PF_SVC_DENIED       = 9, /* blocked by authorize_svc policy */
    CART_PF_HOST_MEMORY_EXCEEDED = 10 /* expected minimum vs profile ceiling */
} cart_preflight_reason_t;

/* Exact 64-byte payload carried inside CART_EV_LAUNCH_FAILED.payload[]
 * (ev.arg0 = cart_preflight_reason_t, ev.arg1 = io_err). Zero implicit padding. */
typedef struct {
    uint32_t expected;
    uint32_t actual;
    char     app_id[CART_APP_ID_MAX];
    char     detail_name[CART_SVC_NAME_MAX];
} cart_launch_fail_payload_t;

typedef enum {
    CART_EV_APP_START     = 1, /* arg0 = effective host memory grant in bytes, payload = args */
    CART_EV_APP_PAUSE     = 2, /* synthesized pre-eject notice under pause budget */
    CART_EV_UI            = 3, /* low-frequency semantic UI event (click/page/etc.) */
    CART_EV_ASYNC_DONE    = 4, /* published from pre-reserved async completion slot */
    CART_EV_SERVICE       = 5, /* async service state update (audio/sensor/net) */
    CART_EV_KEY           = 6, /* semantic hardware key (bezel/volume/dpad/power) */
    CART_EV_TIMER         = 7, /* coalesced periodic or one-shot cartridge timer */
    CART_EV_LAUNCH_FAILED = 8  /* synthesized to caller when async preflight fails */
} cart_event_type_t;

/* CART_EV_KEY arg0: what a key means, never which one it was. 64 to 127 are actions of
 * the app's own, see cart_scene.h. Home, volume and power stay with the host and never
 * reach an app. Page keys reach it only when the UI backend has nothing to turn. */
typedef enum {
    CART_KEY_BACK = 1, CART_KEY_MENU = 2, CART_KEY_SELECT = 3, CART_KEY_PREV = 4, CART_KEY_NEXT = 5,
    CART_KEY_UP = 6, CART_KEY_DOWN = 7, CART_KEY_LEFT = 8, CART_KEY_RIGHT = 9
} cart_key_t;

/* cart_log_msg levels. Longer messages are cut at a character boundary. */
typedef enum { CART_LOG_ERROR = 1, CART_LOG_WARN = 2, CART_LOG_INFO = 3, CART_LOG_DEBUG = 4 } cart_log_level_t;
#define CART_LOG_MSG_MAX 256u

/* Special target_app_gen value: event survives cartridge switches and is
 * delivered to the active cartridge only AFTER CART_EV_APP_START completes. */
#define CART_APP_GEN_SYSTEM ((uint32_t)0u)

/* Bitflags for cart_event_t.flags */
enum {
    CART_EV_FLAG_NONE         = 0u,
    CART_EV_FLAG_PAYLOAD_BLOB = 1u << 0 /* extended payload carried in ev.handle (CART_TYPE_BLOB) */
};

/* 92 bytes, 4-byte aligned, zero implicit padding on both RV32IM ILP32 and LP64. */
typedef struct {
    uint16_t      type;
    uint16_t      source_svc_id;  /* 0 for host system events */
    uint32_t      target_app_gen; /* 0 = system-retained; non-zero = bound to app_gen */
    uint32_t      coalesce_key;   /* 0 = strict FIFO; non-zero = coalesce on (type,source_svc_id,target_app_gen,coalesce_key) */
    uint32_t      arg0;           /* START grant / node_id / req_id / key_code / timer_id / pf_reason */
    int32_t       arg1;           /* status (cart_err_t) / value / flags / io_err */
    cart_handle_t handle;         /* optional materialized handle (e.g. Surface / Blob) */
    uint16_t      payload_len;    /* <= CART_EVENT_INLINE_MAX */
    uint16_t      flags;          /* CART_EV_FLAG_* */
    uint8_t       payload[CART_EVENT_INLINE_MAX];
} cart_event_t;

#endif /* CARTOS_ABI_TYPES_H */
