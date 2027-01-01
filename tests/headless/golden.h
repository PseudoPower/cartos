#ifndef CARTOS_GOLDEN_H
#define CARTOS_GOLDEN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#undef NDEBUG
#include <assert.h>

/* Encoder output equals the fixed bytes. */
#define GOLDEN_ENCODED(w, golden) \
    assert(!(w).bad && (w).len == sizeof(golden) && memcmp((w).buf, (golden), sizeof(golden)) == 0)

/* `accepts` takes the whole sample and refuses every shorter cut and one extra
 * byte. Each cut is an exact-size heap copy, so ASan sees any overrun. */
void golden_cuts(const uint8_t *golden, size_t len, bool (*accepts)(const uint8_t *buf, size_t len));

/* `accepts` refuses the sample with byte `at` replaced by `value`. */
void golden_poke(const uint8_t *golden, size_t len, size_t at, uint8_t value,
                 bool (*accepts)(const uint8_t *buf, size_t len));

#endif
