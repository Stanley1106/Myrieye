#include "backoff.h"

#include <stdlib.h>

uint32_t backoff_next(uint32_t prev_ms, unsigned *seed)
{
    if (prev_ms == 0)
        return BACKOFF_FIRST_MS;
    uint64_t base = (uint64_t)prev_ms * 2;
    if (base > BACKOFF_CAP_MS)
        base = BACKOFF_CAP_MS;
    /* uniform in [0.8 * base, 1.2 * base] */
    uint64_t span = base * 2 / 5;
    return (uint32_t)(base - base / 5 + (uint64_t)rand_r(seed) % (span + 1));
}
