#include "format.h"

#define HOST_ROW "%-5s %-20.20s %-16.16s %-15.15s %6s %6s %6s %-8s %8s %6s\n"

void fmt_age(char *out, size_t n, uint64_t ms)
{
    uint64_t s = ms / 1000;
    if (s < 60)
        snprintf(out, n, "%llus", (unsigned long long)s);
    else if (s < 3600)
        snprintf(out, n, "%llum", (unsigned long long)(s / 60));
    else
        snprintf(out, n, "%lluh", (unsigned long long)(s / 3600));
}

static void fmt_pm(char out[8], uint16_t pm)
{
    snprintf(out, 8, "%u.%u%%", (unsigned)(pm / 10) % 1000, (unsigned)(pm % 10));
}

void fmt_hosts_header(FILE *f)
{
    fprintf(f, HOST_ROW, "ID", "HOSTNAME", "OS", "IP", "CPU", "MEM", "DISK", "STATUS", "LASTSEEN",
            "QUEUED");
}

void fmt_host_row(FILE *f, const struct my_host_info *h, uint64_t now_wall_ms)
{
    char id[12], cpu[8], mem[8], disk[8], age[16] = "-", queued[8];
    snprintf(id, sizeof id, "%u", h->host_id);
    fmt_pm(cpu, h->m.cpu_pm);
    fmt_pm(mem, h->m.mem_pm);
    fmt_pm(disk, h->m.disk_pm);
    if (h->last_seen_wall_ms)
        fmt_age(age, sizeof age,
                now_wall_ms > h->last_seen_wall_ms ? now_wall_ms - h->last_seen_wall_ms : 0);
    snprintf(queued, sizeof queued, "%u", h->queued);
    fprintf(f, HOST_ROW, id, h->hostname, h->os, h->ip, cpu, mem, disk,
            h->online ? "online" : "offline", age, queued);
}

void fmt_stats(FILE *f, const struct my_stats *s)
{
    const struct {
        const char *name;
        uint64_t v;
    } rows[] = {
        {"total_frames", s->total_frames},   {"hellos", s->hellos},
        {"heartbeats", s->heartbeats},       {"execs", s->execs},
        {"active_conns", s->active_conns},   {"hosts_known", s->hosts_known},
        {"hosts_online", s->hosts_online},   {"tasks_queued", s->tasks_queued},
        {"tasks_running", s->tasks_running},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++)
        fprintf(f, "%-14s %llu\n", rows[i].name, (unsigned long long)rows[i].v);
}
