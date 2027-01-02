#ifndef CARTOS_LOADER_H
#define CARTOS_LOADER_H

/* Two-stage loader for .cart images, from files or from mapped Flash. */
#include "cart_file.h"
#include "cart_image.h"

/* Active app, pending switch and a fallback candidate, with one to spare. */
#define CART_LOADER_SLOTS 4u
/* Bytes read and checked per poll, so that one pump stays short. */
#define CART_LOADER_CHUNK 16384u

/* Where an image is: a file to copy into RAM, or memory to run from in place. */
typedef struct {
    const char    *uri;          /* NUL-terminated, for the file API; unused when mapped is set */
    const uint8_t *mapped;       /* 4-byte aligned, readable until the load is released */
    uint32_t       mapped_bytes; /* may exceed the image, as a partition does */
} cart_location_t;

typedef struct {
    cart_sys_hal_t  sys;       /* memory for copied images */
    cart_file_api_t files;     /* zeroed if every image is mapped */
    uint32_t        isa_flags; /* what the runner supports, CART_IMAGE_ISA_* */
    /* Finds an application by ID, CART_ERR_NOT_FOUND if there is none. app_id may
     * come from an application, so never paste it into a path unchecked. out is
     * zeroed beforehand; uri only has to last until the next call. */
    cart_err_t    (*find)(void *ctx, const char *app_id, cart_location_t *out);
    void           *find_ctx;
} cart_loader_cfg_t;

typedef struct {
    uint32_t          load_id; /* 0 = free */
    void             *file;    /* open from begin_inspect to the end of the body */
    const uint8_t    *mapped;
    uint32_t          available; /* file size, or bytes mapped */
    uint32_t          checked;   /* body bytes read and added to the checksums */
    uint8_t          *copy;
    char              app_id[CART_APP_ID_MAX]; /* valid after inspect */
    bool              inspected;
    bool              body;
    cart_image_info_t info;
    uint32_t          crc[3]; /* MANIFEST, RO, DATA so far */
    uint8_t           head[CART_IMAGE_HEAD_MAX]; /* as seen by preflight */
} cart_loader_slot_t;

typedef struct {
    cart_loader_cfg_t  cfg;
    cart_loader_slot_t slots[CART_LOADER_SLOTS];
} cart_loader_t;

void              cart_loader_init(cart_loader_t *l, const cart_loader_cfg_t *cfg);
cart_app_loader_t cart_loader_interface(cart_loader_t *l);

typedef struct {
    cart_scene_t scene[CART_APP_SCENES];
    uint8_t      count;
} cart_ext_scenes_t;

/* Read only the header and manifest using a free slot as scratch space.
 * Uses the same checks and file API as a launch. Keeps no open file. scenes may be NULL. */
cart_err_t cart_loader_read_manifest(cart_loader_t *l, const char *uri, cart_manifest_t *out, char *name,
                                     cart_ext_scenes_t *scenes);

/* The icon of an image file, at CART_ICON_SIDE or half of it. CART_ERR_NOT_FOUND
 * if it has none. out holds side * side / 2 bytes, undefined after an error. */
cart_err_t cart_loader_read_icon(cart_loader_t *l, const char *uri, uint32_t side, uint8_t *out);

/* Loads not yet released. Zero after shutdown. */
uint32_t cart_loader_live(const cart_loader_t *l);

/* ---- Two loaders as one. The first one wins: put the built-in applications
 * there, and no file can take the place of one, the fallback included. ---- */
typedef struct {
    cart_app_loader_t first;
    cart_app_loader_t second;
    struct {
        uint32_t                 load_id; /* 0 = free */
        const cart_app_loader_t *owner;
    } slots[CART_LOADER_SLOTS];
} cart_loader_pair_t;

/* The pair must stay where it is while in use. */
void              cart_loader_pair_init(cart_loader_pair_t *p, const cart_app_loader_t *first,
                                        const cart_app_loader_t *second);
cart_app_loader_t cart_loader_pair_interface(cart_loader_pair_t *p);

#endif /* CARTOS_LOADER_H */
