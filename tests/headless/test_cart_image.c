/* .cart format and loaders, without an interpreter. */
#include "cart_build.h"
#include "cart_loader.h"
#include "cart_source.h"

#include <stdlib.h>

static uint8_t  manifest[256];
static uint32_t manifest_len;
static uint8_t  code[40000];
static const uint8_t data[5] = {1, 2, 3, 4, 5};
static uint8_t  good[48000], work[48000];
static uint32_t good_len;

static void setup(void)
{
    manifest_len = (uint32_t)cart_tlv_minimal(manifest, "app");
    for (uint32_t i = 0u; i < sizeof(code); ++i) code[i] = (uint8_t)(i * 7u + (i >> 8));
    const cart_build_section_t s[] = {
        {1u, 0u, manifest, manifest_len}, {2u, 0u, code, 39998u}, {3u, 0u, data, sizeof(data)},
        {4u, 0u, (const uint8_t *)"icon!", 5u}, {77u, 0u, (const uint8_t *)"later", 5u}
    };
    good_len = cart_build(good, sizeof(good), s, 5u);
}

static cart_err_t parse_work(cart_image_info_t *info)
{
    cart_seal(work, good_len, false);
    return cart_image_parse(work, CART_IMAGE_HEAD_MAX, CART_IMAGE_ISA_RVC, info);
}

static void test_crc(void)
{
    assert(cart_crc32(0u, (const uint8_t *)"123456789", 9u) == 0xCBF43926u); /* the usual check value */
    const uint32_t part = cart_crc32(0u, (const uint8_t *)"1234", 4u);
    assert(cart_crc32(part, (const uint8_t *)"56789", 5u) == 0xCBF43926u);
}

static void test_parse(void)
{
    cart_image_info_t info;
    memcpy(work, good, good_len);
    assert(parse_work(&info) == CART_OK);
    assert(info.head_bytes == 64u + 5u * 16u && info.file_size == good_len && info.ram_bytes == 2048u);
    assert(info.ro.length == 39998u && info.data.length == 5u && info.data.offset % 4u == 0u);
    assert(info.load_bytes == info.data.offset + 5u && info.load_bytes < good_len);
    for (uint32_t i = 0u; i < 16u; ++i) work[32u + i] = (uint8_t)(i + 1u);
    assert(parse_work(&info) == CART_OK && info.build_id[0] == 1u && info.build_id[15] == 16u);
    assert(cart_image_parse(work, info.head_bytes, CART_IMAGE_ISA_RVC, &info) == CART_OK);
    assert(cart_image_parse(work, info.head_bytes - 1u, CART_IMAGE_ISA_RVC, &info) == CART_ERR_INVALID);
    assert(cart_image_parse(work, 63u, CART_IMAGE_ISA_RVC, &info) == CART_ERR_INVALID);
    assert(cart_image_parse(NULL, 0u, 0u, &info) == CART_ERR_INVALID);
    for (uint32_t i = 0u; i < info.head_bytes; ++i) { /* the checksum covers all of it */
        memcpy(work, good, good_len);
        work[i] ^= 0x10u;
        assert(cart_image_parse(work, CART_IMAGE_HEAD_MAX, CART_IMAGE_ISA_RVC, &info) != CART_OK);
    }

    enum { ROW = CART_IMAGE_HEADER, W = CART_IMAGE_SECTION };
    static const struct {
        uint32_t   at, size, value;
        cart_err_t err;
    } t[] = { /* one field changed, checksum right */
        {0u, 4u, 0x54524143u, CART_OK},          /* as it was: "CART" */
        {0u, 1u, 'D', CART_ERR_INVALID},
        {4u, 2u, 2u, CART_ERR_VERSION},
        {6u, 2u, 68u, CART_ERR_INVALID},
        {8u, 4u, 1u, CART_OK},
        {8u, 4u, 2u, CART_ERR_VERSION},
        {12u, 4u, UINT32_MAX, CART_ERR_INVALID},
        {16u, 4u, CART_GUEST_RO_BASE + 2u, CART_ERR_INVALID}, /* 2-byte aligned without RVC */
        {16u, 4u, CART_GUEST_RO_BASE + 39996u, CART_OK},
        {16u, 4u, CART_GUEST_RO_BASE + 40000u, CART_ERR_INVALID},
        {16u, 4u, CART_GUEST_RO_BASE - 4u, CART_ERR_INVALID},
        {16u, 4u, CART_GUEST_RW_BASE, CART_ERR_INVALID},
        {16u, 4u, 0u, CART_ERR_INVALID},
        {20u, 4u, 1024u + 96u + 5u, CART_OK},
        {20u, 4u, 1024u + 96u + 4u, CART_ERR_INVALID},
        {20u, 4u, 1024u, CART_ERR_INVALID},
        {20u, 4u, 0u, CART_ERR_INVALID},
        {20u, 4u, CART_GUEST_SEGMENT_MAX, CART_OK},
        {20u, 4u, CART_GUEST_SEGMENT_MAX + 1u, CART_ERR_INVALID},
        {20u, 4u, UINT32_MAX, CART_ERR_INVALID},
        {24u, 4u, 0u, CART_ERR_INVALID},
        {24u, 4u, 1000u, CART_ERR_INVALID},
        {24u, 4u, 2032u, CART_ERR_INVALID},
        {24u, 4u, 0xFFFFFFF0u, CART_ERR_INVALID},
        {28u, 2u, 1u, CART_ERR_INVALID},
        {28u, 2u, 4u, CART_ERR_INVALID}, /* sections no longer start after the table */
        {28u, 2u, 9u, CART_ERR_INVALID},
        {28u, 2u, 0xFFFFu, CART_ERR_INVALID},
        {30u, 2u, 1u, CART_ERR_INVALID},
        {48u, 1u, 1u, CART_ERR_INVALID},
        {59u, 1u, 1u, CART_ERR_INVALID},
        {ROW, 2u, 0u, CART_ERR_INVALID},
        {ROW, 2u, 2u, CART_ERR_INVALID},         /* repeated type */
        {ROW + 2u, 2u, 1u, CART_OK},             /* known, so the flag asks for nothing */
        {ROW + 2u, 2u, 2u, CART_ERR_INVALID},
        {ROW + 4u, 4u, 148u, CART_ERR_INVALID},
        {ROW + 8u, 4u, 0u, CART_ERR_INVALID},
        {ROW + 8u, 4u, UINT32_MAX, CART_ERR_INVALID},
        {ROW + W, 2u, 3u, CART_ERR_INVALID},     /* no RO */
        {ROW + W + 8u, 4u, 0u, CART_ERR_INVALID},
        {ROW + 2u * W + 4u, 4u, 0u, CART_ERR_INVALID},
        {ROW + 4u * W, 2u, 4u, CART_ERR_INVALID},
        {ROW + 4u * W + 2u, 2u, 1u, CART_ERR_VERSION}, /* unknown and required */
        {ROW + 3u * W + 2u, 2u, 1u, CART_OK},
        {ROW + 4u * W + 8u, 4u, 6u, CART_ERR_INVALID},
    };
    for (size_t i = 0u; i < sizeof(t) / sizeof(t[0]); ++i) {
        memcpy(work, good, good_len);
        for (uint32_t b = 0u; b < t[i].size; ++b) work[t[i].at + b] = (uint8_t)(t[i].value >> 8u * b);
        assert(parse_work(&info) == t[i].err);
    }

    for (uint32_t d = 0u; d < 3u; ++d) { /* no byte outside a section, none missing */
        memcpy(work, good, good_len);
        cart_put32(work + 12, good_len - 1u + d);
        assert(parse_work(&info) == (d == 1u ? CART_OK : CART_ERR_INVALID));
    }
    memcpy(work, good, good_len); /* half-word entry, with and without RVC in the host */
    cart_put32(work + 8, CART_IMAGE_ISA_RVC);
    cart_put32(work + 16, CART_GUEST_RO_BASE + 2u);
    assert(parse_work(&info) == CART_OK);
    assert(cart_image_parse(work, CART_IMAGE_HEAD_MAX, 0u, &info) == CART_ERR_VERSION);
    cart_put32(work + 16, CART_GUEST_RO_BASE + 1u);
    assert(parse_work(&info) == CART_ERR_INVALID);
    cart_put32(work + 16, CART_GUEST_RO_BASE + 39998u); /* one past the end */
    assert(parse_work(&info) == CART_ERR_INVALID);
}

static uint32_t small(const cart_build_section_t *more, uint32_t count)
{
    static cart_build_section_t s[CART_IMAGE_MAX_SECTIONS + 1u];
    s[0] = (cart_build_section_t){1u, 0u, manifest, manifest_len};
    s[1] = (cart_build_section_t){2u, 0u, code, 10u};
    for (uint32_t i = 0u; i < count; ++i) s[2u + i] = more[i];
    memset(work, 0, 1024u);
    return cart_build(work, 1024u, s, 2u + count);
}

static void test_section_lists(void)
{
    static const cart_build_section_t six[] = {
        {3u, 0u, data, 5u}, {4u, 0u, data, 3u}, {5u, 1u, data, 4u}, {6u, 0u, data, 1u},
        {7u, 0u, data, 2u}, {0xFFFFu, 0u, data, 0u} /* empty, right at the end */
    };
    cart_image_info_t info;
    uint32_t len = small(NULL, 0u); /* no DATA */
    assert(cart_image_parse(work, len, 0u, &info) == CART_OK);
    assert(info.load_bytes == info.ro.offset + 10u && info.load_bytes == len && info.data.length == 0u);
    cart_put32(work + 20, 1024u + 96u); /* room for stack and event, nothing else */
    cart_seal(work, len, false);
    assert(cart_image_parse(work, len, 0u, &info) == CART_OK);
    cart_put32(work + 20, 1024u + 95u);
    cart_seal(work, len, false);
    assert(cart_image_parse(work, len, 0u, &info) == CART_ERR_INVALID);
    len = small(six, 6u); /* as many as there may be */
    assert(cart_image_parse(work, len, 0u, &info) == CART_OK && info.data.length == 5u);
    static const cart_build_section_t seven[] = {
        {3u, 0u, data, 5u}, {4u, 0u, data, 3u}, {5u, 0u, data, 4u}, {6u, 0u, data, 1u},
        {7u, 0u, data, 2u}, {8u, 0u, data, 2u}, {9u, 0u, data, 2u}
    };
    len = small(seven, 7u);
    assert(cart_image_parse(work, len, 0u, &info) == CART_ERR_INVALID);
    static const cart_build_section_t empty = {3u, 0u, data, 0u};
    len = small(&empty, 1u);
    assert(cart_image_parse(work, len, 0u, &info) == CART_ERR_INVALID);
}

/* Claims too large to build for real: only the head is ever needed. */
static void test_huge_claims(void)
{
    cart_image_info_t info;
    static const struct { uint32_t manifest, ro; cart_err_t err; } t[] = {
        {64u, CART_GUEST_SEGMENT_MAX, CART_OK}, {64u, CART_GUEST_SEGMENT_MAX + 4u, CART_ERR_INVALID},
        {4096u, 4u, CART_OK}, {4100u, 4u, CART_ERR_INVALID}
    };
    for (size_t i = 0u; i < 4u; ++i) {
        memset(work, 0, 96u);
        memcpy(work, good, 64u);
        cart_put16(work + 28, 2u);
        cart_put16(work + 64, 1u);
        cart_put32(work + 68, 96u);
        cart_put32(work + 72, t[i].manifest);
        cart_put16(work + 80, 2u);
        cart_put32(work + 84, 96u + t[i].manifest);
        cart_put32(work + 88, t[i].ro);
        cart_put32(work + 12, 96u + t[i].manifest + t[i].ro);
        cart_seal(work, 96u, false);
        assert(cart_image_parse(work, 96u, 0u, &info) == t[i].err);
    }
}

static cart_err_t decode(const uint8_t *tlv, size_t len, cart_manifest_t *m, char *name)
{
    static const cart_image_info_t info = {.ram_bytes = 4096u, .load_bytes = 777u};
    /* A heap copy of the exact size, for AddressSanitizer. */
    uint8_t *p = (uint8_t *)malloc(len ? len : 1u);
    assert(p);
    if (len) memcpy(p, tlv, len);
    const cart_err_t err = cart_image_manifest(p, len, &info, true, m, name);
    free(p);
    return err;
}

static void test_manifest(void)
{
    static cart_manifest_t m;
    static uint8_t t[2048];
    char name[CART_APP_NAME_MAX];
    size_t n = cart_tlv_minimal(t, "we-read_2.0");
    n = cart_tlv(t, n, 3u, "1.2.0", 5u);
    n = cart_tlv(t, n, 5u, "\0\0\1\0", 4u);
    n = cart_tlv(t, n, 6u, "\0\0\2\0", 4u);
    n = cart_tlv(t, n, 7u, "\1\0ui.tree", 9u);
    n = cart_tlv(t, n, 7u, "\2\1reader", 8u);
    n = cart_tlv(t, n, 8u, "\1\0audio", 7u);
    n = cart_tlv(t, n, 0x8001u, "whatever", 8u); /* unknown, may be ignored */
    assert(decode(t, n, &m, name) == CART_OK);
    assert(strcmp(m.id, "we-read_2.0") == 0 && strcmp(name, "Test") == 0 && m.abi_ver == 1u);
    assert(m.arch == CART_ARCH_RV32IM && m.ram_bytes == 4096u && m.image_bytes == 777u);
    assert(m.resources.host_memory_min_bytes == 65536u);
    assert(m.resources.host_memory_preferred_bytes == 131072u);
    assert(m.req_count == 2u && m.opt_count == 1u);
    assert(strcmp(m.requires_svc[0].name, "ui.tree") == 0 && m.requires_svc[0].major_ver == 1u);
    assert(strcmp(m.requires_svc[1].name, "reader") == 0 && m.requires_svc[1].major_ver == 0x0102u);
    assert(strcmp(m.optional_svc[0].name, "audio") == 0);
    for (size_t cut = 1u; cut < 4u; ++cut) assert(decode(t, n - cut, &m, NULL) == CART_ERR_INVALID);
    for (size_t cut = 0u; cut < n; ++cut) (void)decode(t, cut, &m, NULL); /* never reads past */

    static const struct { uint16_t tag; const char *v; size_t len; cart_err_t err; } extra[] = {
        {3u, "1.0", 3u, CART_OK}, {0x8000u, "", 0u, CART_OK}, {0xFFFFu, "x", 1u, CART_OK},
        {0u, "x", 1u, CART_ERR_INVALID}, {9u, "x", 1u, CART_ERR_INVALID},
        {0x7FFFu, "x", 1u, CART_ERR_INVALID}, {1u, "again", 5u, CART_ERR_INVALID},
        {2u, "again", 5u, CART_ERR_INVALID}, {4u, "\1\0", 2u, CART_ERR_INVALID},
        {3u, "", 0u, CART_ERR_INVALID}, {3u, "1\n", 2u, CART_ERR_INVALID},
        {3u, "0123456789012345678901234567890123456789012345678901234567890123", 64u, CART_ERR_INVALID},
        {3u, "012345678901234567890123456789012345678901234567890123456789012", 63u, CART_OK},
        {5u, "\0\0", 2u, CART_ERR_INVALID}, {6u, "\0\0\0\0\0", 5u, CART_ERR_INVALID},
        {7u, "\1\0", 2u, CART_ERR_INVALID}, {7u, "\1", 1u, CART_ERR_INVALID},
        {7u, "\0\0kv", 4u, CART_ERR_INVALID}, {7u, "\1\0.kv", 5u, CART_ERR_INVALID},
        {7u, "\1\0k v", 5u, CART_ERR_INVALID}, {8u, "\1\0k\0v", 5u, CART_ERR_INVALID},
        {8u, "\1\0abcdefghijklmnopqrstuvw", 25u, CART_OK},
        {8u, "\1\0abcdefghijklmnopqrstuvwx", 26u, CART_ERR_INVALID},
    };
    for (size_t i = 0u; i < sizeof(extra) / sizeof(extra[0]); ++i) {
        n = cart_tlv(t, cart_tlv_minimal(t, "app"), extra[i].tag, extra[i].v, extra[i].len);
        assert(decode(t, n, &m, NULL) == extra[i].err);
    }

    static const struct { const char *id, *name; cart_err_t err; } text[] = {
        {"0123456789012345678901234567890", "x", CART_OK}, /* 31 bytes */
        {"01234567890123456789012345678901", "x", CART_ERR_INVALID},
        {"09AZaz", "~ x", CART_OK}, {"a@", "x", CART_ERR_INVALID}, {"a[", "x", CART_ERR_INVALID},
        {"a`", "x", CART_ERR_INVALID}, {"a{", "x", CART_ERR_INVALID}, {"a:", "x", CART_ERR_INVALID},
        {"", "x", CART_ERR_INVALID}, {"-a", "x", CART_ERR_INVALID}, {".a", "x", CART_ERR_INVALID},
        {"a/b", "x", CART_ERR_INVALID}, {"a b", "x", CART_ERR_INVALID}, {"é", "x", CART_ERR_INVALID},
        {"a", "", CART_ERR_INVALID}, {"a", "微信读书", CART_OK}, {"a", "bad\xFF", CART_ERR_INVALID},
        {"a", "tab\t", CART_ERR_INVALID}, {"a", "del\x7F", CART_ERR_INVALID},
        {"a", "01234567890123456789012345678901234567890123456", CART_OK}, /* 47 bytes */
        {"a", "012345678901234567890123456789012345678901234567", CART_ERR_INVALID}
    };
    for (size_t i = 0u; i < sizeof(text) / sizeof(text[0]); ++i) {
        n = cart_tlv(t, 0u, 1u, text[i].id, strlen(text[i].id));
        n = cart_tlv(t, n, 2u, text[i].name, strlen(text[i].name));
        n = cart_tlv(t, n, 4u, "\1\0", 2u);
        assert(decode(t, n, &m, NULL) == text[i].err);
    }
    static const struct { const char *abi; size_t len; cart_err_t err; } abi[] = {
        {"\0\1", 2u, CART_OK}, {"\0\0", 2u, CART_ERR_INVALID}, {"\1\0\0\0", 4u, CART_ERR_INVALID},
        {"\1", 1u, CART_ERR_INVALID}
    };
    for (size_t i = 0u; i < 4u; ++i) {
        n = cart_tlv(t, 0u, 1u, "a", 1u);
        n = cart_tlv(t, n, 2u, "a", 1u);
        assert(decode(t, cart_tlv(t, n, 4u, abi[i].abi, abi[i].len), &m, NULL) == abi[i].err);
    }
    for (uint32_t missing = 0u; missing < 3u; ++missing) {
        n = 0u;
        if (missing != 0u) n = cart_tlv(t, n, 1u, "a", 1u);
        if (missing != 1u) n = cart_tlv(t, n, 2u, "a", 1u);
        if (missing != 2u) n = cart_tlv(t, n, 4u, "\1\0", 2u);
        assert(decode(t, n, &m, NULL) == CART_ERR_INVALID);
    }
    for (uint32_t count = 16u; count <= 17u; ++count) { /* most dependencies, one too many */
        n = cart_tlv_minimal(t, "app");
        for (uint32_t i = 0u; i < count; ++i) {
            const uint8_t dep[] = {1u, 0u, (uint8_t)('a' + i)};
            n = cart_tlv(t, n, 7u, dep, sizeof(dep));
        }
        assert(decode(t, n, &m, NULL) == (count == 16u ? CART_OK : CART_ERR_INVALID));
    }
    n = cart_tlv_minimal(t, "app"); /* padding has to be zero */
    assert(decode(t, n, &m, NULL) == CART_OK);
    t[7] = 1u;
    assert(t[6] == 'p' && decode(t, n, &m, NULL) == CART_ERR_INVALID);
}

/* What keys can do in an application: one that is damaged is left out, and the
 * application runs all the same. */
static void test_scenes(void)
{
    static cart_manifest_t m;
    static uint8_t t[2048];
    static cart_scene_t s[CART_APP_SCENES + 1u];
#define SCENE(text, ok) {text, sizeof(text) - 1u, ok}
    static const struct { const char *v; size_t len; bool ok; } one[] = {
        SCENE("reading\0阅读\0", true), SCENE("reading\0阅读\0@目录\0C刷新屏幕\0", true),
        SCENE("reading\0阅读", false), SCENE("reading", false), SCENE("", false), SCENE("\0x\0", false),
        SCENE("reading\0\0", false), SCENE("rea/ding\0x\0", false), SCENE("reading\0x\0@", false),
        SCENE("reading\0x\0?a\0", false), SCENE("reading\0x\0\x80" "a\0", false), SCENE("reading\0x\0@\0", false),
        SCENE("0123456789abcdef\0x\0", false), SCENE("0123456789abcde\0x\0", true),
        SCENE("r\0x\0@a\0Aa\0Ba\0Ca\0Da\0Ea\0Fa\0Ga\0", true),
        SCENE("r\0x\0@a\0Aa\0Ba\0Ca\0Da\0Ea\0Fa\0Ga\0Ha\0", false)
    };
#undef SCENE
    for (size_t i = 0u; i < sizeof(one) / sizeof(one[0]); ++i) {
        const size_t n = cart_tlv(t, cart_tlv_minimal(t, "app"), 0x8009u, one[i].v, one[i].len);
        assert(decode(t, n, &m, NULL) == CART_OK);
        assert(cart_image_scenes(t, n, s, CART_APP_SCENES) == (one[i].ok ? 1u : 0u));
    }
    size_t n = cart_tlv(t, cart_tlv_minimal(t, "app"), 0x8009u, one[2].v, one[2].len);
    n = cart_tlv(t, n, 0x8009u, one[1].v, one[1].len);
    assert(cart_image_scenes(t, n, s, CART_APP_SCENES) == 1u && strcmp(s[0].id, "reading") == 0 &&
           strcmp(s[0].name, "阅读") == 0 && s[0].count == 2u && s[0].action[0].id == 64u &&
           strcmp(s[0].action[1].name, "刷新屏幕") == 0 && s[0].action[1].id == 67u);
    for (size_t cut = 0u; cut < n; ++cut) { /* never reads past */
        uint8_t *p = (uint8_t *)malloc(cut ? cut : 1u);
        assert(p);
        memcpy(p, t, cut);
        (void)cart_image_scenes(p, cut, s, CART_APP_SCENES);
        free(p);
    }
    n = cart_tlv_minimal(t, "app");
    assert(cart_image_scenes(t, n, s, CART_APP_SCENES) == 0u); /* as files were before */
    for (uint32_t i = 0u; i < 6u; ++i) n = cart_tlv(t, n, 0x8009u, one[0].v, one[0].len);
    assert(cart_image_scenes(t, n, s, CART_APP_SCENES) == CART_APP_SCENES);
}

/* ---- Loader over a file in memory that can fail or change. ---- */
static struct {
    uint8_t  bytes[48000];
    uint64_t size;
    uint32_t open, reads, largest;
    uint32_t fail_read; /* 1 = the next one */
    uint32_t allocs, fail_alloc;
    bool     mapped;
    uint32_t shift;
} disk;
static cart_loader_t loader;
static cart_app_loader_t api;

static void *d_alloc(void *ctx, size_t size)
{
    (void)ctx;
    if (disk.fail_alloc && --disk.fail_alloc == 0u) return NULL;
    ++disk.allocs;
    return malloc(size);
}
static void d_free(void *ctx, void *p)
{
    (void)ctx;
    assert(p && disk.allocs > 0u);
    --disk.allocs;
    free(p);
}
static cart_err_t d_open(void *ctx, const char *uri, size_t len, void **out_file, uint64_t *out_size)
{
    (void)ctx;
    if (len != 8u || memcmp(uri, "app.cart", 8u) != 0) return CART_ERR_NOT_FOUND;
    ++disk.open;
    *out_file = &disk;
    *out_size = disk.size;
    return CART_OK;
}
static cart_err_t d_read(void *ctx, void *file, uint64_t offset, void *dst, size_t n)
{
    (void)ctx;
    assert(file == &disk && offset + n <= disk.size); /* never asks for more than there was */
    ++disk.reads;
    if (n > disk.largest) disk.largest = (uint32_t)n;
    if (disk.fail_read && --disk.fail_read == 0u) return CART_ERR_IO;
    memcpy(dst, disk.bytes + offset, n);
    return CART_OK;
}
static void d_close(void *ctx, void *file) { (void)ctx; assert(file == &disk); --disk.open; }
static cart_err_t d_find(void *ctx, const char *id, cart_location_t *out)
{
    (void)ctx;
    if (strcmp(id, "no-uri") == 0) return CART_OK;
    if (strcmp(id, "app") != 0 && strcmp(id, "gone") != 0) return CART_ERR_NOT_FOUND;
    out->uri = strcmp(id, "app") == 0 ? "app.cart" : "gone.cart";
    if (disk.mapped) {
        out->mapped = disk.bytes + disk.shift;
        out->mapped_bytes = (uint32_t)disk.size;
    }
    return CART_OK;
}

static void insert(void)
{
    memset(&disk, 0, sizeof(disk));
    memcpy(disk.bytes, good, good_len);
    disk.size = good_len;
    cart_loader_init(&loader, &(cart_loader_cfg_t){
        .sys = {.alloc_fn = d_alloc, .free_fn = d_free},
        .files = {.open = d_open, .read_at = d_read, .close = d_close},
        .isa_flags = CART_IMAGE_ISA_RVC, .find = d_find
    });
    api = cart_loader_interface(&loader);
}

static const uint8_t *loaded;
static size_t loaded_len;
static uint32_t polls;

static cart_err_t stage1(uint32_t id, cart_manifest_t *m, bool *xip)
{
    cart_err_t err = api.begin_inspect(api.ctx, "app", id);
    if (err != CART_OK) return err;
    return api.poll_inspect(api.ctx, id, m, xip, &err) == CART_LOAD_READY ? CART_OK : err;
}

static cart_err_t stage2(uint32_t id)
{
    cart_err_t err = api.begin_load_body(api.ctx, id);
    if (err != CART_OK) return err;
    cart_load_status_t st;
    polls = 0u;
    do {
        ++polls;
        st = api.poll_load_body(api.ctx, id, &loaded, &loaded_len, &err);
    } while (st == CART_LOAD_PENDING);
    assert((st == CART_LOAD_READY) == (err == CART_OK));
    return err;
}

static void eject(uint32_t id)
{
    api.release_load(api.ctx, id, NULL);
    assert(cart_loader_live(&loader) == 0u && disk.open == 0u && disk.allocs == 0u);
}

static void test_loader(void)
{
    static cart_manifest_t m;
    bool xip = true;
    insert();
    assert(stage1(7u, &m, &xip) == CART_OK && !xip && strcmp(m.id, "app") == 0);
    assert(disk.open == 1u && disk.allocs == 0u); /* only the head is kept */
    assert(stage2(7u) == CART_OK && loaded_len == m.image_bytes && loaded_len < good_len);
    assert(memcmp(loaded, good, loaded_len) == 0 && disk.open == 0u);
    assert(polls == 3u && disk.largest == CART_LOADER_CHUNK);
    eject(7u);

    /* Run in place from a partition larger than the image. */
    insert();
    disk.mapped = true;
    disk.size = good_len + 100u;
    assert(stage1(1u, &m, &xip) == CART_OK && xip && m.image_bytes == 0u);
    assert(stage2(1u) == CART_OK && loaded == disk.bytes && polls == 3u);
    assert(disk.reads == 0u && disk.allocs == 0u);
    eject(1u);
    disk.size = good_len;
    assert(stage1(1u, &m, &xip) == CART_OK);
    eject(1u);
    disk.size = good_len - 1u;
    assert(stage1(1u, &m, &xip) == CART_ERR_INVALID);
    eject(1u);
    disk.shift = 2u;
    assert(stage1(1u, &m, &xip) == CART_ERR_INVALID && cart_loader_live(&loader) == 0u);

    /* A file has exactly the size it claims. */
    for (int32_t d = -1; d <= 1; d += 2) {
        insert();
        disk.size = (uint64_t)((int64_t)good_len + d);
        assert(stage1(1u, &m, &xip) == CART_ERR_INVALID);
        eject(1u);
    }
    const uint64_t sizes[] = {0u, 10u, 64u, 143u, (uint64_t)UINT32_MAX + 1u + good_len};
    for (size_t i = 0u; i < 5u; ++i) {
        insert();
        disk.size = sizes[i];
        assert(stage1(1u, &m, &xip) == CART_ERR_INVALID);
        eject(1u);
    }

    /* Any single damaged byte is found, in preflight or when loading. */
    const uint32_t ro = cart_get32(good + 64 + 16 + 4);
    const uint32_t icon = cart_get32(good + 64 + 3 * 16 + 4);
    for (uint32_t i = 0u; i < good_len; i += i < 400u || i > icon - 1060u ? 1u : 997u) {
        insert();
        disk.bytes[i] ^= 1u;
        disk.mapped = i % 2u != 0u;
        cart_err_t err = stage1(1u, &m, &xip);
        assert((err != CART_OK) == (i < ro)); /* all that preflight relies on */
        if (err == CART_OK) err = stage2(1u);
        assert((err == CART_OK) == (i >= icon - 3u)); /* the icon is not even read */
        eject(1u);
    }

    /* The image changes after preflight. */
    insert();
    assert(stage1(1u, &m, &xip) == CART_OK);
    cart_put32(disk.bytes + 20, 4096u);
    cart_seal(disk.bytes, good_len, true);
    assert(stage2(1u) == CART_ERR_STALE);
    eject(1u);

    /* Every read and every allocation may fail. */
    for (uint32_t i = 1u; i <= 5u; ++i) {
        insert();
        disk.fail_read = i;
        cart_err_t err = stage1(1u, &m, &xip);
        assert(err == (i <= 2u ? CART_ERR_IO : CART_OK));
        if (i > 2u) assert(stage2(1u) == CART_ERR_IO);
        eject(1u);
    }
    for (uint32_t i = 1u; i <= 2u; ++i) {
        insert();
        disk.fail_alloc = i;
        assert(stage1(1u, &m, &xip) == (i == 1u ? CART_ERR_NOMEM : CART_OK));
        if (i == 2u) assert(stage2(1u) == CART_ERR_NOMEM);
        eject(1u);
    }

    /* Order of calls, IDs, slots, and release half way. */
    insert();
    cart_err_t err;
    assert(api.begin_inspect(api.ctx, "app", 0u) == CART_ERR_INVALID);
    assert(api.begin_inspect(api.ctx, "other", 1u) == CART_ERR_NOT_FOUND);
    assert(api.begin_inspect(api.ctx, "gone", 1u) == CART_ERR_NOT_FOUND);
    assert(api.poll_inspect(api.ctx, 1u, &m, &xip, &err) == CART_LOAD_ERROR && err == CART_ERR_NOT_FOUND);
    assert(api.begin_load_body(api.ctx, 1u) == CART_ERR_NOT_FOUND);
    for (uint32_t i = 1u; i <= CART_LOADER_SLOTS; ++i) {
        assert(api.begin_inspect(api.ctx, "app", i) == CART_OK);
        assert(api.begin_inspect(api.ctx, "app", i) == CART_ERR_INVALID);
    }
    assert(api.begin_inspect(api.ctx, "app", 9u) == CART_ERR_BUSY);
    assert(cart_loader_live(&loader) == CART_LOADER_SLOTS);
    assert(api.begin_load_body(api.ctx, 1u) == CART_ERR_INVALID); /* not inspected */
    assert(api.poll_load_body(api.ctx, 1u, &loaded, &loaded_len, &err) == CART_LOAD_ERROR);
    assert(api.poll_inspect(api.ctx, 1u, &m, &xip, &err) == CART_LOAD_READY);
    assert(api.begin_load_body(api.ctx, 1u) == CART_OK);
    assert(api.begin_load_body(api.ctx, 1u) == CART_ERR_INVALID);
    assert(api.poll_load_body(api.ctx, 1u, &loaded, &loaded_len, &err) == CART_LOAD_PENDING);
    api.release_load(api.ctx, 99u, NULL);
    api.release_load(api.ctx, 0u, NULL);
    for (uint32_t i = CART_LOADER_SLOTS; i > 1u; --i) api.release_load(api.ctx, i, NULL);
    eject(1u);

    loader.cfg.files.open = NULL; /* a product with nothing but mapped images */
    assert(api.begin_inspect(api.ctx, "app", 1u) == CART_ERR_INVALID);
    assert(api.begin_inspect(api.ctx, "no-uri", 1u) == CART_ERR_INVALID);
    loader.cfg.files.open = d_open;
    assert(api.begin_inspect(api.ctx, "no-uri", 1u) == CART_ERR_INVALID);
}

/* ---- Two loaders. Which one answers shows in the ABI version. ---- */
typedef struct {
    const char *id;
    uint16_t    abi;
    cart_err_t  err; /* instead of NOT_FOUND */
    uint32_t    live, bodies;
} fake_t;

static cart_err_t f_inspect(void *ctx, const char *id, uint32_t load_id)
{
    fake_t *f = (fake_t *)ctx;
    (void)load_id;
    if (f->err != CART_OK) return f->err;
    if (strcmp(id, f->id) != 0 && strcmp(id, "both") != 0) return CART_ERR_NOT_FOUND;
    ++f->live;
    return CART_OK;
}
static cart_load_status_t f_poll(void *ctx, uint32_t id, cart_manifest_t *m, bool *xip, cart_err_t *err)
{
    (void)id;
    m->abi_ver = ((const fake_t *)ctx)->abi;
    *xip = true;
    *err = CART_OK;
    return CART_LOAD_READY;
}
static cart_err_t f_body(void *ctx, uint32_t id) { (void)id; ++((fake_t *)ctx)->bodies; return CART_OK; }
static cart_load_status_t f_poll_body(void *ctx, uint32_t id, const uint8_t **buf, size_t *len, cart_err_t *err)
{
    (void)id;
    *buf = (const uint8_t *)((const fake_t *)ctx)->id;
    *len = 1u;
    *err = CART_OK;
    return CART_LOAD_READY;
}
static void f_release(void *ctx, uint32_t id, const uint8_t *buf)
{
    (void)id; (void)buf;
    --((fake_t *)ctx)->live;
}

static void test_pair(void)
{
    static cart_manifest_t m;
    static cart_loader_pair_t pair;
    fake_t f[2] = {{.id = "built-in", .abi = 1u}, {.id = "file", .abi = 2u}};
    cart_app_loader_t l[2];
    for (uint32_t i = 0u; i < 2u; ++i) {
        l[i] = (cart_app_loader_t){&f[i], f_inspect, f_poll, f_body, f_poll_body, f_release};
    }
    cart_loader_pair_init(&pair, &l[0], &l[1]);
    const cart_app_loader_t p = cart_loader_pair_interface(&pair);
    bool xip;
    cart_err_t err;
    const uint8_t *buf;
    size_t len;
    const struct { const char *id; uint16_t abi; } t[] = {{"built-in", 1u}, {"file", 2u}, {"both", 1u}};
    for (uint32_t i = 0u; i < 3u; ++i) {
        assert(p.begin_inspect(p.ctx, t[i].id, i + 1u) == CART_OK);
        assert(p.begin_inspect(p.ctx, t[i].id, i + 1u) == CART_ERR_INVALID);
        assert(p.poll_inspect(p.ctx, i + 1u, &m, &xip, &err) == CART_LOAD_READY && m.abi_ver == t[i].abi);
        assert(p.begin_load_body(p.ctx, i + 1u) == CART_OK);
        assert(p.poll_load_body(p.ctx, i + 1u, &buf, &len, &err) == CART_LOAD_READY);
        assert(buf == (const uint8_t *)f[t[i].abi - 1u].id);
    }
    assert(f[0].live == 2u && f[1].live == 1u && f[0].bodies == 2u && f[1].bodies == 1u);
    assert(p.begin_inspect(p.ctx, "nobody", 8u) == CART_ERR_NOT_FOUND);
    assert(p.begin_inspect(p.ctx, "file", 0u) == CART_ERR_INVALID);
    assert(p.begin_inspect(p.ctx, "file", 4u) == CART_OK);
    assert(p.begin_inspect(p.ctx, "file", 5u) == CART_ERR_BUSY);
    assert(p.poll_inspect(p.ctx, 5u, &m, &xip, &err) == CART_LOAD_ERROR && err == CART_ERR_NOT_FOUND);
    assert(p.begin_load_body(p.ctx, 5u) == CART_ERR_NOT_FOUND);
    assert(p.poll_load_body(p.ctx, 0u, &buf, &len, &err) == CART_LOAD_ERROR);
    p.release_load(p.ctx, 5u, NULL);
    for (uint32_t i = 1u; i <= 4u; ++i) {
        p.release_load(p.ctx, i, NULL);
        p.release_load(p.ctx, i, NULL); /* second time does nothing */
    }
    assert(f[0].live == 0u && f[1].live == 0u);
    assert(p.begin_inspect(p.ctx, "file", 1u) == CART_OK); /* its slots are free again */
    p.release_load(p.ctx, 1u, NULL);
    f[0].err = CART_ERR_IO; /* trouble with a built-in is not a reason to try a file */
    assert(p.begin_inspect(p.ctx, "both", 1u) == CART_ERR_IO && f[1].live == 0u);
}

/* The icon is read on request, through a small buffer, and never for a start. */
static void test_icon(void)
{
    static uint8_t pixels[CART_ICON_BYTES], out[CART_ICON_BYTES], half[CART_ICON_BYTES / 4u];
    for (uint32_t i = 0u; i < sizeof(pixels); ++i) pixels[i] = (uint8_t)(i * 7u);
    /* One pixel of half the size: 15, 0 over 1, 2 makes 4.5, rounded up. */
    pixels[0] = 0xF0u;
    pixels[CART_ICON_SIDE / 2u] = 0x12u;
    cart_build_section_t s[] = {
        {1u, 0u, manifest, manifest_len}, {2u, 0u, code, 64u}, {4u, 0u, pixels, sizeof(pixels)}
    };
    const uint32_t old = good_len;
    insert();
    assert(cart_loader_read_icon(&loader, "app.cart", CART_ICON_SIDE, out) == CART_ERR_INVALID); /* 5 bytes */
    good_len = cart_build(disk.bytes, sizeof(disk.bytes), s, 3u);
    disk.size = good_len;
    assert(cart_loader_read_icon(&loader, "app.cart", CART_ICON_SIDE, out) == CART_OK);
    assert(memcmp(out, pixels, sizeof(out)) == 0 && disk.largest <= 512u);
    assert(cart_loader_read_icon(&loader, "app.cart", CART_ICON_SIDE / 2u, half) == CART_OK);
    assert(half[0] >> 4 == 5u);
    assert(cart_loader_read_icon(&loader, "app.cart", 32u, half) == CART_ERR_INVALID);
    assert(cart_loader_read_icon(&loader, "gone.cart", CART_ICON_SIDE, out) == CART_ERR_NOT_FOUND);

    static cart_ext_app_t ext;
    static uint8_t kept[CART_ICON_BYTES / 4u];
    cart_source_t src;
    cart_icon_t icon;
    for (uint32_t broken = 0u; broken < 2u; ++broken) { /* a broken icon is none, the rest goes on */
        cart_source_init(&src, NULL, &ext, 1u);
        src.icons = kept;
        src.icon_side = CART_ICON_SIDE / 2u;
        if (broken) disk.bytes[good_len - 1u] ^= 1u;
        assert(cart_source_add_file(&src, &loader, "app.cart", true) == CART_OK && src.count == 1u);
        const cart_icons_t icons = cart_source_icons(&src);
        assert(icons.find(icons.ctx, src.ext[0].manifest.id, &icon) == !broken);
        assert(!icons.find(icons.ctx, "nobody", &icon));
        if (!broken) assert(icon.side == CART_ICON_SIDE / 2u && memcmp(icon.pixels, half, sizeof(half)) == 0);
    }
    s[2].len = 0u;
    good_len = cart_build(disk.bytes, sizeof(disk.bytes), s, 2u);
    disk.size = good_len;
    assert(cart_loader_read_icon(&loader, "app.cart", CART_ICON_SIDE, out) == CART_ERR_NOT_FOUND);
    for (uint32_t n = 1u; n < 3u; ++n) {
        disk.fail_read = n;
        assert(cart_loader_read_icon(&loader, "app.cart", CART_ICON_SIDE, out) != CART_OK);
    }
    assert(!disk.open && !disk.allocs && cart_loader_live(&loader) == 0u);
    good_len = old;
}

static void test_scan_errors(void)
{
    static cart_ext_app_t ext;
    cart_source_t src;
    cart_source_init(&src, NULL, &ext, 1u);
    insert();
    disk.bytes[CART_IMAGE_HEADER + 5u * CART_IMAGE_SECTION] ^= 1u;
    assert(cart_source_add_file(&src, &loader, "app.cart", true) == CART_ERR_INVALID);
    assert(!src.count && !disk.open && !disk.allocs);
    insert();
    /* A mandatory unknown tag claiming a native architecture is not part of v1. */
    uint8_t *tlv = disk.bytes + CART_IMAGE_HEADER + 5u * CART_IMAGE_SECTION;
    cart_put16(tlv, 9u);
    cart_seal(disk.bytes, good_len, true);
    assert(cart_source_add_file(&src, &loader, "app.cart", true) == CART_ERR_INVALID);
    assert(!src.count && !disk.open && !disk.allocs);
}

int main(void)
{
    setup();
    test_scan_errors();
    test_crc();
    test_parse();
    test_section_lists();
    test_huge_claims();
    test_manifest();
    test_scenes();
    test_loader();
    test_pair();
    test_icon();
    return 0;
}
