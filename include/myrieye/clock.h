#ifndef MYRIEYE_CLOCK_H
#define MYRIEYE_CLOCK_H

#include <stdint.h>

uint64_t my_now_ms(void);  /* CLOCK_MONOTONIC */
uint64_t my_now_us(void);  /* CLOCK_MONOTONIC */
uint64_t my_wall_ms(void); /* CLOCK_REALTIME, ms since epoch */
/* Formats as "2026-12-11T06:03:05.123Z" (24 chars + NUL). */
void my_wall_iso8601(uint64_t wall_ms, char out[32]);

#endif
