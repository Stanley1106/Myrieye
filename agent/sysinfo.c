#include "sysinfo.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

int sysinfo_identity(char machine_id[MY_STR], char hostname[MY_STR], char os[MY_STR])
{
    struct utsname u;
    if (uname(&u) < 0)
        return -1;
    snprintf(hostname, MY_STR, "%.63s", u.nodename);
    snprintf(os, MY_STR, "Linux %.57s", u.release);
    machine_id[0] = '\0';
    FILE *f = fopen("/etc/machine-id", "r");
    if (f) {
        if (fgets(machine_id, MY_STR, f))
            machine_id[strcspn(machine_id, " \r\n")] = '\0';
        fclose(f);
    }
    if (machine_id[0] == '\0')
        snprintf(machine_id, MY_STR, "%.63s", u.nodename);
    return 0;
}

static int read_cpu(struct cpu_sample *s)
{
    unsigned long long v[8] = {0};
    FILE *f = fopen("/proc/stat", "r");
    if (!f)
        return -1;
    int n = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3],
                   &v[4], &v[5], &v[6], &v[7]);
    fclose(f);
    if (n < 4) {
        errno = EPROTO;
        return -1;
    }
    s->idle = v[3] + v[4]; /* idle + iowait */
    s->total = 0;
    for (int i = 0; i < 8; i++)
        s->total += v[i];
    return 0;
}

static uint16_t mem_pm(void)
{
    unsigned long long total = 0, avail = 0, v;
    char key[64];
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f)
        return 0;
    while (fscanf(f, "%63s %llu kB\n", key, &v) == 2) {
        if (strcmp(key, "MemTotal:") == 0)
            total = v;
        else if (strcmp(key, "MemAvailable:") == 0)
            avail = v;
    }
    fclose(f);
    return total && avail <= total ? (uint16_t)((total - avail) * 1000 / total) : 0;
}

static uint16_t disk_pm(void)
{
    struct statvfs st;
    if (statvfs("/", &st) < 0)
        return 0;
    unsigned long long used = st.f_blocks - st.f_bfree, denom = used + st.f_bavail;
    return denom ? (uint16_t)(used * 1000 / denom) : 0;
}

static uint64_t uptime_s(void)
{
    double up = 0;
    FILE *f = fopen("/proc/uptime", "r");
    if (f) {
        if (fscanf(f, "%lf", &up) != 1)
            up = 0;
        fclose(f);
    }
    return (uint64_t)up;
}

int sysinfo_metrics(struct cpu_sample *prev, struct my_metrics *m)
{
    struct cpu_sample now;
    if (read_cpu(&now) < 0)
        return -1;
    uint64_t dt = now.total - prev->total, di = now.idle - prev->idle;
    m->cpu_pm = dt && di <= dt ? (uint16_t)((dt - di) * 1000 / dt) : 0;
    *prev = now;
    m->mem_pm = mem_pm();
    m->disk_pm = disk_pm();
    m->uptime_s = uptime_s();
    return 0;
}
