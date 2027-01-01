/* Generated descriptors equal hand-written ones, field by field. */
#include "bare_sample_manifest.h"
#include "weread_sample_manifest.h"

#include <string.h>

#undef NDEBUG
#include <assert.h>

static const cart_manifest_t weread = {
    .id = "weread", .abi_ver = 1u, .arch = CART_ARCH_NATIVE, .ram_bytes = 262144u,
    .req_count = 8u, .opt_count = 2u,
    .requires_svc = {{"ui.tree", 1u}, {"reader", 1u}, {"http", 1u}, {"fs", 1u},
                     {"kv", 1u}, {"timer", 1u}, {"archive", 1u}, {"crypto", 1u}},
    .optional_svc = {{"audio", 1u}, {"frontlight", 1u}},
    .resources = {1572864u, 3145728u}
};
static const cart_manifest_t bare = {.id = "bare", .abi_ver = 1u, .arch = CART_ARCH_NATIVE};

static void same(const cart_manifest_t *a, const cart_manifest_t *b)
{
    assert(memcmp(a->id, b->id, sizeof(a->id)) == 0);
    assert(a->abi_ver == b->abi_ver && a->arch == b->arch);
    assert(a->ram_bytes == b->ram_bytes && a->image_bytes == b->image_bytes);
    assert(a->req_count == b->req_count && a->opt_count == b->opt_count);
    assert(memcmp(a->requires_svc, b->requires_svc, sizeof(a->requires_svc)) == 0);
    assert(memcmp(a->optional_svc, b->optional_svc, sizeof(a->optional_svc)) == 0);
    assert(memcmp(&a->resources, &b->resources, sizeof(a->resources)) == 0);
}

int main(void)
{
    same(&weread_sample_manifest, &weread);
    same(&bare_sample_manifest, &bare);
    assert(strcmp(weread_sample_name, "微信\"读书\"?") == 0);
    assert(strcmp(bare_sample_name, "Bare") == 0);
    return 0;
}
