#ifndef CARTOS_TEST_NAP_H
#define CARTOS_TEST_NAP_H

#include <stdint.h>
#include <time.h>

/* For tests with real threads. Under one second. */
static inline void nap_us(uint32_t us)
{
    const struct timespec t = {.tv_nsec = (long)us * 1000L};
    (void)nanosleep(&t, NULL);
}

#endif /* CARTOS_TEST_NAP_H */
