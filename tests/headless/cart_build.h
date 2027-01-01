#ifndef CARTOS_HEADLESS_CART_BUILD_H
#define CARTOS_HEADLESS_CART_BUILD_H

/* Builds .cart images by hand, so that broken ones can be made on purpose. */
#include "cart_image.h"

#undef NDEBUG
#include <assert.h>
#include <string.h>

typedef struct {
    uint16_t       type;
    uint16_t       flags;
    const uint8_t *data;
    uint32_t       len;
} cart_build_section_t;

/* Little-endian fields in place. */
void     cart_put16(uint8_t *p, uint32_t v);
void     cart_put32(uint8_t *p, uint32_t v);
uint32_t cart_get32(const uint8_t *p);

/* Writes header, table and sections with entry at the start of RO, a 1 KiB stack
 * and 2 KiB of RAM. Returns the size. out must be zeroed and large enough. */
uint32_t cart_build(uint8_t *out, size_t cap, const cart_build_section_t *s, uint32_t count);

/* Recomputes the header checksum, and with sections also theirs, whatever the
 * table says; sections outside the len bytes are left alone. */
void cart_seal(uint8_t *image, size_t len, bool sections);

/* Appends one manifest field. Returns the new length. */
size_t cart_tlv(uint8_t *out, size_t at, uint16_t tag, const void *value, size_t len);
/* id, name "Test" and ABI 1. */
size_t cart_tlv_minimal(uint8_t *out, const char *id);

#endif
