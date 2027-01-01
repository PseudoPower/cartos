#include "golden.h"

#include <stdlib.h>

static bool try_copy(const uint8_t *src, size_t len, size_t extra, size_t at, uint8_t value,
                     bool (*accepts)(const uint8_t *buf, size_t len))
{
    uint8_t *copy = (uint8_t *)calloc(1u, len + extra + (len + extra == 0u));
    assert(copy);
    memcpy(copy, src, len);
    if (at < len) copy[at] = value;
    const bool ok = accepts(copy, len + extra);
    free(copy);
    return ok;
}

void golden_cuts(const uint8_t *golden, size_t len, bool (*accepts)(const uint8_t *buf, size_t len))
{
    for (size_t n = 0u; n < len; ++n) assert(!try_copy(golden, n, 0u, SIZE_MAX, 0u, accepts));
    assert(try_copy(golden, len, 0u, SIZE_MAX, 0u, accepts));
    assert(!try_copy(golden, len, 1u, SIZE_MAX, 0u, accepts));
}

void golden_poke(const uint8_t *golden, size_t len, size_t at, uint8_t value,
                 bool (*accepts)(const uint8_t *buf, size_t len))
{
    assert(at < len && golden[at] != value);
    assert(!try_copy(golden, len, 0u, at, value, accepts));
}
