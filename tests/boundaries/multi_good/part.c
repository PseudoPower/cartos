#include "part.h"
#include <string.h>

uint32_t multi_good_helper(uint32_t x)
{
    uint8_t buf[4];
    memset(buf, 0, sizeof(buf));
    return x + buf[0] + 1u;
}
