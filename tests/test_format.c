#include "../console/format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "t.h"

/* Runs fn into a memory stream and returns the text (caller frees). */
static char *capture_row(const struct my_host_info *h, uint64_t now)
{
    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    fmt_host_row(f, h, now);
    fclose(f);
    return buf;
}

static struct my_host_info sample(void)
{
    struct my_host_info h;
    memset(&h, 0, sizeof h);
    h.host_id = 7;
    h.online = 0;
    strcpy(h.hostname, "lab-pc-07");
    strcpy(h.os, "Linux 6.6.114.1-microsoft-standard-WSL2");
    strcpy(h.ip, "10.0.0.7");
    h.m = (struct my_metrics){123, 456, 1000, 99};
    h.last_seen_wall_ms = 1000000;
    h.queued = 2;
    return h;
}

static void test_fmt_host_row(void)
{
    struct my_host_info h = sample();
    char *got = capture_row(&h, 1000000 + 4000);
    T_EQ_STR(got,
             "7     lab-pc-07            Linux 6.6.114.1- 10.0.0.7         12.3%  45.6% 100.0% "
             "offline        4s      2\n");
    free(got);
}

static void test_fmt_last_seen(void)
{
    char out[16];
    fmt_age(out, sizeof out, 4000);
    T_EQ_STR(out, "4s");
    fmt_age(out, sizeof out, 180000);
    T_EQ_STR(out, "3m");
    fmt_age(out, sizeof out, 7200000);
    T_EQ_STR(out, "2h");
}

static void test_fmt_never_seen(void)
{
    struct my_host_info h = sample();
    h.last_seen_wall_ms = 0;
    h.online = 1;
    char *got = capture_row(&h, 5000);
    T_ASSERT(strstr(got, " online ") != NULL);
    T_ASSERT(strstr(got, "        -      2\n") != NULL);
    free(got);
}

static void test_fmt_stats(void)
{
    struct my_stats s = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    fmt_stats(f, &s);
    fclose(f);
    T_ASSERT(strstr(buf, "total_frames   1\n") == buf);
    T_ASSERT(strstr(buf, "hosts_online   7\n") != NULL);
    T_ASSERT(strstr(buf, "tasks_running  9\n") != NULL);
    free(buf);
}

static struct my_task_info task_sample(void)
{
    struct my_task_info t;
    memset(&t, 0, sizeof t);
    t.task_id = 12;
    t.host_id = 3;
    strcpy(t.hostname, "lab-pc-03");
    t.state = MY_TASK_DONE;
    t.exit_code = 0;
    t.duration_ms = 38;
    strcpy(t.command, "df -h /");
    t.out = (const uint8_t *)"Filesystem\n";
    t.out_len = 11;
    return t;
}

static char *capture_task(void (*fn)(FILE *, const struct my_task_info *),
                          const struct my_task_info *t)
{
    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    fn(f, t);
    fclose(f);
    return buf;
}

static void test_fmt_task_row(void)
{
    struct my_task_info t = task_sample();
    char *got = capture_task(fmt_task_row, &t);
    T_EQ_STR(got, "12     3      lab-pc-03            DONE         0      38ms df -h /\n");
    free(got);
    t.state = MY_TASK_FAILED;
    t.fail_code = MY_ERR_DISCONNECTED;
    got = capture_task(fmt_task_row, &t);
    T_EQ_STR(got, "12     3      lab-pc-03            FAILED       -         - df -h /\n");
    free(got);
}

static void test_fmt_task_detail(void)
{
    struct my_task_info t = task_sample();
    t.flags = MY_EXEC_TRUNCATED;
    char *got = capture_task(fmt_task_detail, &t);
    T_ASSERT(strstr(got, "task:     12\n") == got);
    T_ASSERT(strstr(got, "\nstate:    DONE\n") != NULL);
    T_ASSERT(strstr(got, "\nflags:    truncated\n") != NULL);
    T_ASSERT(strstr(got, "\ncommand:  df -h /\n") != NULL);
    T_ASSERT(strstr(got, "\n\nFilesystem\n") != NULL);
    free(got);
}

static void test_fmt_exec_summary(void)
{
    struct my_task_info t = task_sample();
    char *got = capture_task(fmt_exec_summary, &t);
    T_EQ_STR(got, "[lab-pc-03] task=12 exit=0 (38 ms)\n");
    free(got);
    t.state = MY_TASK_TIMEOUT;
    t.fail_code = MY_ERR_TIMEOUT;
    got = capture_task(fmt_exec_summary, &t);
    T_EQ_STR(got, "[lab-pc-03] task=12 TIMEOUT (TIMEOUT)\n");
    free(got);
}

int main(void)
{
    T_RUN(test_fmt_host_row);
    T_RUN(test_fmt_last_seen);
    T_RUN(test_fmt_never_seen);
    T_RUN(test_fmt_stats);
    T_RUN(test_fmt_task_row);
    T_RUN(test_fmt_task_detail);
    T_RUN(test_fmt_exec_summary);
    T_DONE();
}
