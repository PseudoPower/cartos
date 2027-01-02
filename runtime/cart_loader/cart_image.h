#ifndef CARTOS_IMAGE_H
#define CARTOS_IMAGE_H

/* The .cart file format, version 1. Pure functions over bytes: no allocation,
 * no I/O. Nothing in a file is trusted, and no check relies on arithmetic that
 * could wrap. Layout: docs/2026-12-31-cartvm-design.md section 7, in cartvm. */
#include "cart_host.h"
#include "cart_scene.h"

#define CART_IMAGE_FORMAT       1u
#define CART_IMAGE_HEADER       64u
#define CART_IMAGE_SECTION      16u
#define CART_IMAGE_MAX_SECTIONS 8u
#define CART_IMAGE_HEAD_MAX     (CART_IMAGE_HEADER + CART_IMAGE_MAX_SECTIONS * CART_IMAGE_SECTION)
#define CART_IMAGE_MANIFEST_MAX 4096u

#define CART_IMAGE_ISA_RVC      1u /* isa_flags: compressed instructions */

/* Guest addresses. The writable segment holds, from low to high: stack, event
 * copy, .data, .bss, application state. */
#define CART_GUEST_RO_BASE      0x10000000u
#define CART_GUEST_RW_BASE      0x20000000u
#define CART_GUEST_SEGMENT_MAX  0x10000000u
#define CART_GUEST_EVENT_BYTES  96u

typedef struct {
    uint32_t offset;
    uint32_t length; /* 0 = section absent */
    uint32_t crc;
} cart_image_part_t;

typedef struct {
    uint32_t          isa_flags;
    uint32_t          file_size;
    uint32_t          entry;
    uint32_t          ram_bytes;
    uint32_t          stack_bytes;
    uint8_t           build_id[16];
    uint32_t          head_bytes; /* header and section table */
    uint32_t          load_bytes; /* file start to the end of DATA, or of RO without one */
    cart_image_part_t manifest;
    cart_image_part_t ro;
    cart_image_part_t data;
    cart_image_part_t icon; /* not part of what is loaded */
} cart_image_info_t;

/* CRC32 as in zlib. Start from 0 and feed the result back in to continue. */
uint32_t cart_crc32(uint32_t crc, const uint8_t *data, size_t len);

/* Checks header and section table. head holds the first len bytes of the image,
 * which must cover both; CART_IMAGE_HEAD_MAX always does. Section contents are
 * not looked at. CART_ERR_VERSION for a newer format or an instruction set
 * outside isa_flags, CART_ERR_INVALID for everything else. */
cart_err_t cart_image_parse(const uint8_t *head, size_t len, uint32_t isa_flags,
                            cart_image_info_t *out);

/* Decodes the MANIFEST section. out takes ram_bytes from the header and
 * image_bytes from copied, which is false for an image run in place. What Core's
 * preflight checks anyway, such as overlapping dependencies, is left to it.
 * out_name (optional) has room for CART_APP_NAME_MAX bytes. */
cart_err_t cart_image_manifest(const uint8_t *tlv, size_t len, const cart_image_info_t *info,
                               bool copied, cart_manifest_t *out, char *out_name);

/* The scenes in a MANIFEST section that cart_image_manifest() has accepted, cap of them
 * at most. One that is damaged is left out: the application runs without. */
uint32_t cart_image_scenes(const uint8_t *tlv, size_t len, cart_scene_t *out, uint32_t cap);

#endif /* CARTOS_IMAGE_H */
