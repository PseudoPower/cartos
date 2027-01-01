/* Cursor rules every message relies on. Message goldens live with each service. */
#include "cart_abi_wire.h"
#include "cart_guest.h"

#undef NDEBUG
#include <assert.h>

static const uint8_t golden[] = {
    0x01, 0x34, 0x12, 0x78, 0x56, 0x34, 0x12, 0xFE, 0xFF, 0xFF, 0xFF,
    'a',  'b',  0,    0,    0,    0,    9,    8
};

static void encode(cart_wr_t *w)
{
    static const uint8_t raw[] = {9, 8};
    cart_wr_u8(w, 1u);
    cart_wr_u16(w, 0x1234u);
    cart_wr_u32(w, 0x12345678u);
    cart_wr_i32(w, -2);
    cart_wr_str(w, "ab", 4u);
    cart_wr_zero(w, 2u);
    cart_wr_bytes(w, raw, sizeof(raw));
}

static bool decode(const uint8_t *buf, size_t len)
{
    char s[4] = {0};
    uint8_t raw[2] = {0};
    cart_rd_t r = cart_rd_init(buf, len);
    const bool ok = cart_rd_u8(&r) == 1u && cart_rd_u16(&r) == 0x1234u &&
                    cart_rd_u32(&r) == 0x12345678u && cart_rd_i32(&r) == -2;
    cart_rd_str(&r, s, sizeof(s));
    cart_rd_zero(&r, 2u);
    cart_rd_bytes(&r, raw, sizeof(raw));
    return ok && strcmp(s, "ab") == 0 && raw[0] == 9u && raw[1] == 8u && cart_rd_done(&r);
}

int main(void)
{
    uint8_t buf[sizeof(golden) + 1u];
    for (size_t cap = 0u; cap <= sizeof(golden); ++cap) {
        memset(buf, 0xEE, sizeof(buf));
        cart_wr_t w = cart_wr_init(buf, cap);
        encode(&w);
        assert(w.bad == (cap < sizeof(golden)));
        assert(w.len <= cap);
        for (size_t i = cap; i < sizeof(buf); ++i) assert(buf[i] == 0xEEu);
    }
    assert(memcmp(buf, golden, sizeof(golden)) == 0);

    /* Odd base address: no aligned access anywhere. */
    uint8_t shifted[sizeof(golden) + 1u];
    memcpy(shifted + 1, golden, sizeof(golden));
    assert(decode(shifted + 1, sizeof(golden)));
    for (size_t len = 0u; len < sizeof(golden); ++len) assert(!decode(golden, len));

    shifted[1 + 13] = 1u; /* text no longer terminated cleanly */
    assert(!decode(shifted + 1, sizeof(golden)));
    shifted[1 + 13] = 0u;
    shifted[1 + 15] = 1u; /* reserved byte */
    assert(!decode(shifted + 1, sizeof(golden)));

    cart_wr_t w = cart_wr_init(buf, sizeof(buf));
    cart_wr_str(&w, "abcd", 4u); /* no room for NUL */
    assert(w.bad && w.len == 0u);
    w = cart_wr_init(buf, sizeof(buf));
    cart_wr_str(&w, "\xFF", 4u); /* invalid UTF-8 */
    assert(w.bad && w.len == 0u);
    w = cart_wr_init(NULL, 0u);
    assert(!w.bad);
    cart_rd_t r = cart_rd_init(NULL, 0u);
    assert(cart_rd_done(&r));
    r = cart_rd_init(NULL, 4u);
    assert(cart_rd_u32(&r) == 0u && !cart_rd_done(&r));

    static const uint8_t bad_utf8_field[4] = {0xFFu, 0u, 0u, 0u};
    r = cart_rd_init(bad_utf8_field, sizeof(bad_utf8_field));
    char tmp_s[4] = {0};
    cart_rd_str(&r, tmp_s, sizeof(tmp_s));
    assert(r.bad && !cart_rd_done(&r));

    r = cart_rd_init(golden, sizeof(golden));
    cart_rd_bytes(&r, NULL, 2u);
    assert(r.bad);
    r = cart_rd_init(golden, sizeof(golden));
    cart_rd_str(&r, NULL, 4u);
    assert(r.bad);
    return 0;
}
