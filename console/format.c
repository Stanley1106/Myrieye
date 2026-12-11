#include "format.h"

#include <string.h>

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

#define TASK_ROW "%-6s %-6s %-20.20s %-8s %5s %9s %s\n"

void fmt_tasks_header(FILE *f)
{
    fprintf(f, TASK_ROW, "TASK", "HOST", "HOSTNAME", "STATE", "EXIT", "DURATION", "COMMAND");
}

void fmt_task_row(FILE *f, const struct my_task_info *t)
{
    char id[12], host[12], code[12] = "-", dur[16] = "-";
    snprintf(id, sizeof id, "%u", t->task_id);
    snprintf(host, sizeof host, "%u", t->host_id);
    if (t->state == MY_TASK_DONE) {
        snprintf(code, sizeof code, "%d", t->exit_code);
        snprintf(dur, sizeof dur, "%ums", t->duration_ms);
    }
    fprintf(f, TASK_ROW, id, host, t->hostname, my_task_state_name(t->state), code, dur,
            t->command);
}

static void fmt_flags(char *out, size_t n, uint8_t flags)
{
    snprintf(out, n, "%s%s%s", flags & MY_EXEC_TRUNCATED ? "truncated" : "",
             (flags & MY_EXEC_TRUNCATED) && (flags & MY_EXEC_TIMED_OUT) ? "," : "",
             flags & MY_EXEC_TIMED_OUT ? "timed_out" : "");
    if (!out[0])
        snprintf(out, n, "-");
}

void fmt_task_detail(FILE *f, const struct my_task_info *t)
{
    char flags[32];
    fmt_flags(flags, sizeof flags, t->flags);
    fprintf(f, "task:     %u\n", t->task_id);
    fprintf(f, "host:     %u (%s)\n", t->host_id, t->hostname);
    fprintf(f, "state:    %s\n", my_task_state_name(t->state));
    if (t->fail_code)
        fprintf(f, "error:    %s\n", my_err_name(t->fail_code));
    if (t->state == MY_TASK_DONE) {
        fprintf(f, "exit:     %d\n", t->exit_code);
        fprintf(f, "duration: %u ms\n", t->duration_ms);
    }
    fprintf(f, "flags:    %s\n", flags);
    fprintf(f, "command:  %s\n", t->command);
    if (t->out_len) {
        fputc('\n', f);
        fwrite(t->out, 1, t->out_len, f);
        if (t->out[t->out_len - 1] != '\n')
            fputc('\n', f);
    }
}

void fmt_exec_summary(FILE *f, const struct my_task_info *t)
{
    if (t->state == MY_TASK_DONE) {
        char flags[32] = "";
        if (t->flags) {
            fmt_flags(flags + 2, sizeof flags - 2, t->flags);
            memcpy(flags, " [", 2);
            strcat(flags, "]");
        }
        fprintf(f, "[%s] task=%u exit=%d (%u ms)%s\n", t->hostname, t->task_id, t->exit_code,
                t->duration_ms, flags);
    } else {
        fprintf(f, "[%s] task=%u %s", t->hostname, t->task_id, my_task_state_name(t->state));
        if (t->fail_code)
            fprintf(f, " (%s)", my_err_name(t->fail_code));
        fputc('\n', f);
    }
}
