#include "cart_image.h"

#include "cart_abi_wire.h"

#include <string.h>

enum { SECTION_MANIFEST = 1, SECTION_RO = 2, SECTION_DATA = 3, SECTION_ICON = 4, SECTION_SIGNATURE = 5 };
#define SECTION_REQUIRED 1u /* flags: reject the file if the type is unknown */

enum {
    TAG_ID = 1, TAG_NAME = 2, TAG_VERSION = 3, TAG_ABI = 4, TAG_HOST_MIN = 5, TAG_HOST_PREFERRED = 6,
    TAG_REQUIRES = 7, TAG_OPTIONAL = 8
};
#define TAG_IGNORABLE   0x8000u
#define TAG_SCENE       (TAG_IGNORABLE | 9u) /* an older host runs the application all the same */
#define APP_VERSION_MAX 64u

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (uint32_t)p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return le16(p) | (uint32_t)le16(p + 2) << 16; }

uint32_t cart_crc32(uint32_t crc, const uint8_t *data, size_t len)
{
    static const uint32_t nibble[16] = {
        0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu, 0x76dc4190u, 0x6b6b51f4u,
        0x4db26158u, 0x5005713cu, 0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
        0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu
    };
    crc = ~crc;
    for (size_t i = 0u; i < len; ++i) {
        crc ^= data[i];
        crc = crc >> 4 ^ nibble[crc & 15u];
        crc = crc >> 4 ^ nibble[crc & 15u];
    }
    return ~crc;
}

static bool all_zero(const uint8_t *p, size_t len)
{
    for (size_t i = 0u; i < len; ++i) {
        if (p[i] != 0u) return false;
    }
    return true;
}

cart_err_t cart_image_parse(const uint8_t *head, size_t len, uint32_t isa_flags,
                            cart_image_info_t *out)
{
    if (len < CART_IMAGE_HEADER || memcmp(head, "CART", 4u) != 0) return CART_ERR_INVALID;
    if (le16(head + 4) != CART_IMAGE_FORMAT) return CART_ERR_VERSION;
    const uint32_t count = le16(head + 28);
    const uint32_t head_bytes = CART_IMAGE_HEADER + count * CART_IMAGE_SECTION;
    if (le16(head + 6) != CART_IMAGE_HEADER || count < 2u || count > CART_IMAGE_MAX_SECTIONS ||
        len < head_bytes) {
        return CART_ERR_INVALID;
    }
    uint32_t crc = cart_crc32(0u, head, CART_IMAGE_HEADER - 4u);
    crc = cart_crc32(crc, head + CART_IMAGE_HEADER, head_bytes - CART_IMAGE_HEADER);
    if (crc != le32(head + 60) || !all_zero(head + 30, 2u) || !all_zero(head + 48, 12u)) {
        return CART_ERR_INVALID;
    }

    cart_image_info_t info = {
        .isa_flags = le32(head + 8), .file_size = le32(head + 12), .entry = le32(head + 16),
        .ram_bytes = le32(head + 20), .stack_bytes = le32(head + 24), .head_bytes = head_bytes
    };
    memcpy(info.build_id, head + 32, sizeof(info.build_id));
    if ((info.isa_flags & ~isa_flags) != 0u) return CART_ERR_VERSION;

    /* Each section starts where the previous one ends, rounded up to 4. */
    uint32_t end = head_bytes;
    uint32_t last_type = 0u;
    for (uint32_t i = 0u; i < count; ++i) {
        const uint8_t *s = head + CART_IMAGE_HEADER + i * CART_IMAGE_SECTION;
        const uint32_t type = le16(s);
        const uint32_t flags = le16(s + 2);
        const cart_image_part_t part = {le32(s + 4), le32(s + 8), le32(s + 12)};
        if (type <= last_type || flags > SECTION_REQUIRED || end > UINT32_MAX - 3u ||
            part.offset != ((end + 3u) & ~3u) || part.offset > info.file_size ||
            part.length > info.file_size - part.offset) {
            return CART_ERR_INVALID;
        }
        end = part.offset + part.length;
        last_type = type;
        if (type == SECTION_MANIFEST) {
            info.manifest = part;
        } else if (type == SECTION_RO) {
            info.ro = part;
            info.load_bytes = end;
        } else if (type == SECTION_DATA) {
            if (part.length == 0u) return CART_ERR_INVALID;
            info.data = part;
            info.load_bytes = end;
        } else if (type == SECTION_ICON) {
            info.icon = part;
        } else if (type > SECTION_SIGNATURE && flags != 0u) {
            return CART_ERR_VERSION;
        }
    }
    if (end != info.file_size) return CART_ERR_INVALID;

    const uint32_t align = (info.isa_flags & CART_IMAGE_ISA_RVC) ? 2u : 4u;
    if (info.manifest.length == 0u || info.manifest.length > CART_IMAGE_MANIFEST_MAX ||
        info.ro.length == 0u || info.ro.length > CART_GUEST_SEGMENT_MAX ||
        info.entry % align != 0u || info.entry < CART_GUEST_RO_BASE ||
        info.entry - CART_GUEST_RO_BASE >= info.ro.length ||
        info.ram_bytes > CART_GUEST_SEGMENT_MAX || info.stack_bytes == 0u ||
        info.stack_bytes % 16u != 0u || info.stack_bytes > info.ram_bytes ||
        info.ram_bytes - info.stack_bytes < CART_GUEST_EVENT_BYTES ||
        info.ram_bytes - info.stack_bytes - CART_GUEST_EVENT_BYTES < info.data.length) {
        return CART_ERR_INVALID;
    }
    *out = info;
    return CART_OK;
}

/* ---- Manifest. Same rules as tools/cart_manifest_gen.py. ---- */

static bool is_word(uint8_t c)
{
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/* Copies text into dst[cap] with its NUL. An identifier is [A-Za-z0-9][A-Za-z0-9._-]*. */
static bool take_text(char *dst, size_t cap, const uint8_t *p, size_t len, bool identifier)
{
    if (len == 0u || len >= cap || !cart_utf8_valid(p, len)) return false;
    for (size_t i = 0u; i < len; ++i) {
        if (p[i] < 0x20u || p[i] == 0x7Fu) return false;
        const bool punct = p[i] == '.' || p[i] == '_' || p[i] == '-';
        if (identifier && !is_word(p[i]) && (i == 0u || !punct)) return false;
    }
    memcpy(dst, p, len);
    dst[len] = '\0';
    return true;
}

static bool take_dep(cart_svc_dep_t *deps, uint8_t *count, uint32_t max, const uint8_t *p, size_t len)
{
    if (*count >= max || len < 2u || le16(p) == 0u) return false;
    cart_svc_dep_t *d = &deps[(*count)++];
    d->major_ver = le16(p);
    return take_text(d->name, sizeof(d->name), p + 2, len - 2u, true);
}

cart_err_t cart_image_manifest(const uint8_t *tlv, size_t len, const cart_image_info_t *info,
                               bool copied, cart_manifest_t *out, char *out_name)
{
    char name[CART_APP_NAME_MAX];
    char version[APP_VERSION_MAX];
    uint32_t seen = 0u;
    memset(out, 0, sizeof(*out));
    memset(name, 0, sizeof(name));
    out->arch = CART_ARCH_RV32IM; /* whatever the file says, it is never native */
    out->ram_bytes = info->ram_bytes;
    out->image_bytes = copied ? info->load_bytes : 0u;

    size_t at = 0u;
    while (at < len) {
        if (len - at < 4u) return CART_ERR_INVALID;
        const uint32_t tag = le16(tlv + at);
        const size_t n = le16(tlv + at + 2u);
        const size_t room = (n + 3u) & ~(size_t)3u;
        const uint8_t *v = tlv + at + 4u;
        if (room > len - at - 4u || !all_zero(v + n, room - n)) return CART_ERR_INVALID;
        at += 4u + room;

        if (tag != TAG_REQUIRES && tag != TAG_OPTIONAL && tag < 32u) {
            if (seen & 1u << tag) return CART_ERR_INVALID;
            seen |= 1u << tag;
        }
        bool ok;
        switch (tag) {
        case TAG_ID:      ok = take_text(out->id, sizeof(out->id), v, n, true); break;
        case TAG_NAME:    ok = take_text(name, sizeof(name), v, n, false); break;
        case TAG_VERSION: ok = take_text(version, sizeof(version), v, n, false); break;
        case TAG_ABI:
            ok = n == 2u && le16(v) != 0u;
            if (ok) out->abi_ver = le16(v);
            break;
        case TAG_HOST_MIN:
            ok = n == 4u;
            if (ok) out->resources.host_memory_min_bytes = le32(v);
            break;
        case TAG_HOST_PREFERRED:
            ok = n == 4u;
            if (ok) out->resources.host_memory_preferred_bytes = le32(v);
            break;
        case TAG_REQUIRES:
            ok = take_dep(out->requires_svc, &out->req_count, CART_MANIFEST_MAX_REQ, v, n);
            break;
        case TAG_OPTIONAL:
            ok = take_dep(out->optional_svc, &out->opt_count, CART_MANIFEST_MAX_OPT, v, n);
            break;
        default: ok = (tag & TAG_IGNORABLE) != 0u; break;
        }
        if (!ok) return CART_ERR_INVALID;
    }
    const uint32_t needed = 1u << TAG_ID | 1u << TAG_NAME | 1u << TAG_ABI;
    if ((seen & needed) != needed) return CART_ERR_INVALID;
    if (out_name) memcpy(out_name, name, sizeof(name));
    return CART_OK;
}

/* Text up to its NUL. */
static bool take_string(char *dst, size_t cap, const uint8_t **p, size_t *len, bool identifier)
{
    const uint8_t *end = *len != 0u ? (const uint8_t *)memchr(*p, 0, *len) : NULL;
    if (!end) return false;
    const size_t n = (size_t)(end - *p);
    if (!take_text(dst, cap, *p, n, identifier)) return false;
    *p += n + 1u;
    *len -= n + 1u;
    return true;
}

static bool take_scene(cart_scene_t *out, const uint8_t *p, size_t len)
{
    memset(out, 0, sizeof(*out));
    if (!take_string(out->id, sizeof(out->id), &p, &len, true) ||
        !take_string(out->name, sizeof(out->name), &p, &len, false)) {
        return false;
    }
    while (len != 0u) {
        if (out->count == CART_SCENE_ACTIONS) return false;
        cart_scene_action_t *a = &out->action[out->count++];
        a->id = *p++;
        --len;
        if (a->id < CART_ACTION_SCENE_FIRST || a->id > CART_ACTION_SCENE_LAST ||
            !take_string(a->name, sizeof(a->name), &p, &len, false)) {
            return false;
        }
    }
    return true;
}

uint32_t cart_image_scenes(const uint8_t *tlv, size_t len, cart_scene_t *out, uint32_t cap)
{
    uint32_t count = 0u;
    size_t at = 0u;
    while (count < cap && len - at >= 4u) {
        const uint16_t tag = le16(tlv + at);
        const size_t n = le16(tlv + at + 2u), room = (n + 3u) & ~(size_t)3u;
        at += 4u;
        if (room > len - at) break;
        if (tag == TAG_SCENE && take_scene(&out[count], tlv + at, n)) ++count;
        at += room;
    }
    return count;
}
