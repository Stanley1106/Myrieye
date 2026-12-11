#include "../agent/sysinfo.h"

#include <string.h>
#include <time.h>

#include "t.h"

static void test_sysinfo_identity(void)
{
    char mid[MY_STR], host[MY_STR], os[MY_STR];
    memset(mid, 'x', sizeof mid);
    T_EQ_I(sysinfo_identity(mid, host, os), 0);
    T_ASSERT(mid[0] != '\0');
    T_ASSERT(strlen(mid) <= 63);
    T_ASSERT(strchr(mid, '\n') == NULL);
    T_ASSERT(host[0] != '\0');
    T_ASSERT(strncmp(os, "Linux ", 6) == 0);
}

static void test_sysinfo_metrics_range(void)
{
    struct cpu_sample prev = {0, 0};
    struct my_metrics m;
    T_EQ_I(sysinfo_metrics(&prev, &m), 0);
    struct timespec ts = {0, 100 * 1000 * 1000};
    nanosleep(&ts, NULL);
    T_EQ_I(sysinfo_metrics(&prev, &m), 0);
    T_ASSERT(m.cpu_pm <= 1000);
    T_ASSERT(m.mem_pm <= 1000);
    T_ASSERT(m.mem_pm > 0);
    T_ASSERT(m.disk_pm <= 1000);
    T_ASSERT(m.uptime_s > 0);
    T_ASSERT(prev.total > 0);
}

int main(void)
{
    T_RUN(test_sysinfo_identity);
    T_RUN(test_sysinfo_metrics_range);
    T_DONE();
}
