#ifndef MYRIEYE_AGENT_BACKOFF_H
#define MYRIEYE_AGENT_BACKOFF_H

#include <stdint.h>

#define BACKOFF_FIRST_MS 1000u
#define BACKOFF_CAP_MS 30000u

/* Reconnect delay: 0 → 1000 ms; then min(prev * 2, 30000) with ±20 % jitter (≤ 36000). */
uint32_t backoff_next(uint32_t prev_ms, unsigned *seed);

#endif
