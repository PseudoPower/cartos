#include "cart_profile.h"

#include <string.h>

#define KIB(n) ((uint32_t)(n) * 1024u)

/* Only ui.tree is required: design 3.5 lets a product drop any engine, and an
 * application that needs one is stopped by its own preflight. */
#define STANDARD_SERVICES                                     \
    {"ui.tree", 1u, true,  {KIB(512), true, false}},          \
    {"fs",      1u, false, {KIB(256), false, false}},         \
    {"kv",      1u, false, {KIB(64),  false, false}},         \
    {"timer",   1u, false, {KIB(16),  false, false}},         \
    {"power",   1u, false, {KIB(1),   false, false}},         \
    {"files",   1u, false, {KIB(64),  false, false}}

/* One document and two pages. A computer has room for illustrations as well.
 * System pool: shared fonts and decoded images. */
#define READER_SERVICES(kib)                                  \
    {"reader",  1u, false, {KIB(kib), true, false}},          \
    {"image",   1u, false, {KIB(1024), true, false}},         \
    {"archive", 1u, false, {KIB(256), false, false}},         \
    {"crypto",  1u, false, {KIB(64),  false, false}}

#define HTTP_SERVICE  {"http",  1u, false, {KIB(512), false, false}}
/* Playback outlives the app that started it. */
#define AUDIO_SERVICES                                        \
    {"audio",   1u, false, {KIB(256), false, true}}

static const cart_profile_service_t standard_services[] = {STANDARD_SERVICES};
static const cart_profile_service_t reader_services[] = {
    STANDARD_SERVICES, READER_SERVICES(2048), HTTP_SERVICE
};
static const cart_profile_service_t audio_services[] = {
    STANDARD_SERVICES, HTTP_SERVICE, AUDIO_SERVICES
};
static const cart_profile_service_t desktop_services[] = {
    STANDARD_SERVICES, READER_SERVICES(6144), HTTP_SERVICE, AUDIO_SERVICES,
    {"settings", 1u, false, {KIB(1), false, false}},
    {"keys",    1u, false, {KIB(1), false, false}},
    {"wifi",    1u, false, {KIB(1), false, false}}
};

/* A pocket player without external memory: pages of 240 x 135, 100 ms of sound
 * ahead and some 400 tracks to a directory. */
static const cart_profile_service_t player_services[] = {
    {"ui.tree", 1u, true,  {KIB(32), false, false}},
    {"timer",   1u, false, {KIB(1),  false, false}},
    {"audio",   1u, true,  {KIB(40), false, true}},
    {"files",   1u, true,  {KIB(12), false, false}},
    {"settings", 1u, true, {KIB(1), false, false}},
    {"disk",    1u, false, {KIB(1), false, false}},
    {"power",   1u, false, {KIB(1), false, false}}
};

/* A reader with electronic paper and external memory, which also plays music. */
static const cart_profile_service_t paper_services[] = {
    STANDARD_SERVICES, READER_SERVICES(2048), HTTP_SERVICE, AUDIO_SERVICES,
    {"settings", 1u, false, {KIB(1), false, false}},
    {"keys",    1u, false, {KIB(1), false, false}},
    {"disk",    1u, false, {KIB(1), false, false}},
    {"wifi",    1u, false, {KIB(1), false, false}}
};

#define LIST(a) .services = (a), .count = (uint8_t)(sizeof(a) / sizeof((a)[0]))

/* memory: one app, all apps, system, background */
const cart_profile_t cart_profile_minimal = {.name = "minimal"};
const cart_profile_t cart_profile_standard = {
    .name = "standard", .memory = {KIB(512), KIB(1024), KIB(512), 0u}, LIST(standard_services)
};
const cart_profile_t cart_profile_reader = {
    .name = "reader", .memory = {KIB(3072), KIB(4096), KIB(1024), 0u}, LIST(reader_services)
};
const cart_profile_t cart_profile_audio = {
    .name = "audio", .memory = {KIB(1024), KIB(1536), KIB(512), KIB(512)}, LIST(audio_services)
};
const cart_profile_t cart_profile_desktop = {
    .name = "desktop", .memory = {KIB(8192), KIB(16384), KIB(4096), KIB(1024)},
    LIST(desktop_services)
};
const cart_profile_t cart_profile_player = {
    .name = "player", .memory = {KIB(48), KIB(48), 0u, KIB(40)}, LIST(player_services)
};
const cart_profile_t cart_profile_paper = {
    .name = "paper", .memory = {KIB(3072), KIB(4096), KIB(1024), KIB(256)}, LIST(paper_services)
};

static bool profile_ok(const cart_profile_t *p)
{
    if (!p || !p->name || p->name[0] == '\0' || p->count > CART_PROFILE_MAX_SERVICES ||
        (p->count != 0u && !p->services)) {
        return false;
    }
    for (uint32_t i = 0u; i < p->count; ++i) {
        const cart_profile_service_t *s = &p->services[i];
        const char *end = s->name ? (const char *)memchr(s->name, 0, CART_SVC_NAME_MAX) : NULL;
        if (!end || end == s->name || s->version == 0u) return false;
        for (uint32_t j = 0u; j < i; ++j) {
            if (p->services[j].version == s->version &&
                strcmp(p->services[j].name, s->name) == 0) {
                return false;
            }
        }
    }
    return true;
}

/* Returns profile->count when the profile does not list it. */
static uint32_t find_service(const cart_profile_t *p, const cart_service_t *impl)
{
    uint32_t i = 0u;
    while (i < p->count && (p->services[i].version != impl->version ||
                            strcmp(p->services[i].name, impl->name) != 0)) {
        ++i;
    }
    return i;
}

cart_err_t cart_profile_assemble(cart_host_t *host, const cart_profile_t *profile,
                                 const cart_service_t *impls, size_t impl_count,
                                 cart_service_t *storage, size_t storage_cap,
                                 uint32_t *out_missing)
{
    if (out_missing) *out_missing = 0u;
    if (!host || !profile_ok(profile) || (impl_count != 0u && (!impls || !storage))) {
        return CART_ERR_INVALID;
    }
    if (impl_count > storage_cap) return CART_ERR_OVERFLOW;

    uint32_t found = 0u;
    for (size_t i = 0u; i < impl_count; ++i) {
        if (!impls[i].name) return CART_ERR_INVALID;
        const uint32_t at = find_service(profile, &impls[i]);
        if (at == profile->count || ((found >> at) & 1u) != 0u) return CART_ERR_INVALID;
        found |= (uint32_t)1u << at;
        storage[i] = impls[i];
        storage[i].memory = profile->services[at].memory;
    }

    bool complete = true;
    for (uint32_t i = 0u; i < profile->count; ++i) {
        if (((found >> i) & 1u) != 0u) continue;
        if (out_missing) *out_missing |= (uint32_t)1u << i;
        if (profile->services[i].required) complete = false;
    }
    if (!complete) return CART_ERR_NOT_FOUND;

    for (size_t i = 0u; i < impl_count; ++i) {
        const cart_err_t err = cart_register_service(host, &storage[i], NULL);
        if (err != CART_OK) return err;
    }
    return CART_OK;
}
