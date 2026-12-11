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

int main(void)
{
    T_RUN(test_fmt_host_row);
    T_RUN(test_fmt_last_seen);
    T_RUN(test_fmt_never_seen);
    T_RUN(test_fmt_stats);
    T_DONE();
}
