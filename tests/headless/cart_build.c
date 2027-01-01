#include "cart_build.h"

void cart_put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
void cart_put32(uint8_t *p, uint32_t v) { cart_put16(p, v); cart_put16(p + 2, v >> 16); }
uint32_t cart_get32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

uint32_t cart_build(uint8_t *out, size_t cap, const cart_build_section_t *s, uint32_t count)
{
    uint32_t at = CART_IMAGE_HEADER + count * CART_IMAGE_SECTION;
    for (uint32_t i = 0u; i < count; ++i) {
        uint8_t *row = out + CART_IMAGE_HEADER + i * CART_IMAGE_SECTION;
        at = (at + 3u) & ~3u;
        assert(at + s[i].len <= cap);
        cart_put16(row, s[i].type);
        cart_put16(row + 2, s[i].flags);
        cart_put32(row + 4, at);
        cart_put32(row + 8, s[i].len);
        if (s[i].len) memcpy(out + at, s[i].data, s[i].len);
        at += s[i].len;
    }
    memcpy(out, "CART", 4u);
    cart_put16(out + 4, 1u);
    cart_put16(out + 6, CART_IMAGE_HEADER);
    cart_put32(out + 12, at);
    cart_put32(out + 16, CART_GUEST_RO_BASE);
    cart_put32(out + 20, 2048u);
    cart_put32(out + 24, 1024u);
    cart_put16(out + 28, count);
    cart_seal(out, at, true);
    return at;
}

void cart_seal(uint8_t *image, size_t len, bool sections)
{
    uint32_t count = image[28] | (uint32_t)image[29] << 8;
    if (count > (len - CART_IMAGE_HEADER) / CART_IMAGE_SECTION) {
        count = (uint32_t)((len - CART_IMAGE_HEADER) / CART_IMAGE_SECTION);
    }
    for (uint32_t i = 0u; sections && i < count; ++i) {
        uint8_t *row = image + CART_IMAGE_HEADER + i * CART_IMAGE_SECTION;
        const uint32_t at = cart_get32(row + 4), n = cart_get32(row + 8);
        if (at <= len && n <= len - at) cart_put32(row + 12, cart_crc32(0u, image + at, n));
    }
    const uint32_t crc = cart_crc32(0u, image, 60u);
    cart_put32(image + 60, cart_crc32(crc, image + CART_IMAGE_HEADER, count * CART_IMAGE_SECTION));
}

size_t cart_tlv(uint8_t *out, size_t at, uint16_t tag, const void *value, size_t len)
{
    cart_put16(out + at, tag);
    cart_put16(out + at + 2u, (uint32_t)len);
    if (len) memcpy(out + at + 4u, value, len);
    const size_t room = (len + 3u) & ~(size_t)3u;
    memset(out + at + 4u + len, 0, room - len);
    return at + 4u + room;
}

size_t cart_tlv_minimal(uint8_t *out, const char *id)
{
    size_t n = cart_tlv(out, 0u, 1u, id, strlen(id));
    n = cart_tlv(out, n, 2u, "Test", 4u);
    return cart_tlv(out, n, 4u, "\1\0", 2u);
}
