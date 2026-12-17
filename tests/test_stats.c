#include "../agent/stats.h"

#include <string.h>

#include "t.h"

static void test_stats_bucket_monotonic(void)
{
    int prev = -1;
    for (uint64_t us = 1; us <= 10000000; us += us / 64 + 1) {
        int b = stats_bucket(us);
        if (b < prev || b >= STATS_BUCKETS)
            T_FAIL("bucket(%llu) = %d after %d", (unsigned long long)us, b, prev);
        if (stats_bucket_upper(b) < us)
            T_FAIL("upper(%d) = %llu < %llu", b, (unsigned long long)stats_bucket_upper(b),
                   (unsigned long long)us);
        prev = b;
    }
    T_EQ_I(stats_bucket(UINT64_MAX), STATS_BUCKETS - 1);
}

static void test_stats_percentile_uniform(void)
{
    static struct stats s;
    memset(&s, 0, sizeof s);
    for (uint64_t us = 1; us <= 10000; us++)
        stats_record(s.rtt, us);
    T_EQ_U(stats_count(s.rtt), 10000u);
    uint64_t p50 = stats_percentile(s.rtt, 0.50), p99 = stats_percentile(s.rtt, 0.99);
    T_ASSERT(p50 >= 4000 && p50 <= 6000);
    T_ASSERT(p99 >= 9000 && p99 <= 12500);
    T_ASSERT(stats_percentile(s.rtt, 1.0) >= 10000);
}

static void test_stats_empty(void)
{
    static struct stats s;
    memset(&s, 0, sizeof s);
    T_EQ_U(stats_percentile(s.rtt, 0.5), 0u);
    T_EQ_U(stats_count(s.rtt), 0u);
}

static void test_stats_csv_row_uses_the_interval(void)
{
    static struct stats prev, now;
    memset(&prev, 0, sizeof prev);
    memset(&now, 0, sizeof now);
    for (int i = 0; i < 100; i++) { /* old, slow samples */
        stats_record(prev.rtt, 100000);
        stats_record(now.rtt, 100000);
    }
    for (int i = 0; i < 100; i++) /* this second: fast samples only */
        stats_record(now.rtt, 1000);
    atomic_store(&now.active, 7);
    atomic_store(&prev.recv, 50);
    atomic_store(&now.recv, 250);
    atomic_store(&now.sent, 260);
    atomic_store(&now.errors, 1);
    atomic_store(&now.execs, 3);
    char buf[512];
    FILE *f = fmemopen(buf, sizeof buf, "w");
    T_ASSERT(f);
    stats_csv_header(f);
    stats_csv_row(f, &now, &prev, 3.0, 2.0, 10);
    fclose(f);
    char *row = strchr(buf, '\n');
    T_ASSERT(row);
    *row++ = '\0';
    T_EQ_STR(buf, "t_s,conns,target,recv_per_s,rtt_n,rtt_p50_ms,rtt_p99_ms,rtt_max_ms,errors,"
                  "conn_fail,execs");
    /* 200 received over 2 s; the 1 ms samples land in the 1.023 ms bucket. */
    T_EQ_STR(row, "3.0,7,10,100.0,100,1.023,1.023,1.023,1,0,3\n");
}

int main(void)
{
    T_RUN(test_stats_bucket_monotonic);
    T_RUN(test_stats_percentile_uniform);
    T_RUN(test_stats_empty);
    T_RUN(test_stats_csv_row_uses_the_interval);
    T_DONE();
}
