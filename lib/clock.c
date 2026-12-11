#include "myrieye/clock.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static uint64_t ts_us(clockid_t id)
{
    struct timespec ts;
    clock_gettime(id, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

uint64_t my_now_ms(void)
{
    return ts_us(CLOCK_MONOTONIC) / 1000u;
}
uint64_t my_now_us(void)
{
    return ts_us(CLOCK_MONOTONIC);
}
uint64_t my_wall_ms(void)
{
    return ts_us(CLOCK_REALTIME) / 1000u;
}

void my_wall_iso8601(uint64_t wall_ms, char out[32])
{
    time_t s = (time_t)(wall_ms / 1000u);
    struct tm tm;
    gmtime_r(&s, &tm);
    char buf[96];
    snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02d.%03uZ", tm.tm_year + 1900,
             tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec,
             (unsigned)(wall_ms % 1000u));
    memset(out, 0, 32);
    memcpy(out, buf, strnlen(buf, 31));
}
