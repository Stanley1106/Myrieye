#include "stats.h"

int stats_bucket(uint64_t us)
{
    if (us < 4)
        return (int)us;
    int e = 63 - __builtin_clzll(us); /* us is in [2^e, 2^(e+1)) */
    int b = 4 * (e - 1) + (int)((us >> (e - 2)) & 3);
    return b < STATS_BUCKETS ? b : STATS_BUCKETS - 1;
}

uint64_t stats_bucket_upper(int b)
{
    if (b < 4)
        return (uint64_t)b;
    if (b == STATS_BUCKETS - 1)
        return UINT64_MAX;
    int e = b / 4 + 1, sub = b % 4;
    return ((uint64_t)(4 + sub + 1) << (e - 2)) - 1;
}

void stats_record(_Atomic uint64_t *hist, uint64_t us)
{
    atomic_fetch_add_explicit(&hist[stats_bucket(us)], 1, memory_order_relaxed);
}

uint64_t stats_count(_Atomic uint64_t *hist)
{
    uint64_t n = 0;
    for (int i = 0; i < STATS_BUCKETS; i++)
        n += atomic_load_explicit(&hist[i], memory_order_relaxed);
    return n;
}

uint64_t stats_percentile(_Atomic uint64_t *hist, double p)
{
    uint64_t total = stats_count(hist);
    if (total == 0)
        return 0;
    double exact = p * (double)total;
    uint64_t want = (uint64_t)exact, seen = 0;
    if ((double)want < exact || want == 0)
        want++; /* round up: the p-th sample is inside the result */
    for (int i = 0; i < STATS_BUCKETS; i++) {
        seen += atomic_load_explicit(&hist[i], memory_order_relaxed);
        if (seen >= want)
            return stats_bucket_upper(i);
    }
    return stats_bucket_upper(STATS_BUCKETS - 1);
}

void stats_snapshot(struct stats *dst, struct stats *src)
{
    atomic_store(&dst->conn_ok, atomic_load(&src->conn_ok));
    atomic_store(&dst->conn_fail, atomic_load(&src->conn_fail));
    atomic_store(&dst->active, atomic_load(&src->active));
    atomic_store(&dst->sent, atomic_load(&src->sent));
    atomic_store(&dst->recv, atomic_load(&src->recv));
    atomic_store(&dst->errors, atomic_load(&src->errors));
    atomic_store(&dst->execs, atomic_load(&src->execs));
    for (int i = 0; i < STATS_BUCKETS; i++) {
        atomic_store(&dst->rtt[i], atomic_load(&src->rtt[i]));
        atomic_store(&dst->connect[i], atomic_load(&src->connect[i]));
    }
}

static double ms(uint64_t us)
{
    return (double)us / 1000.0;
}

void stats_print_tick(FILE *f, struct stats *now, struct stats *prev, double t_s, double dt_s,
                      int target)
{
    double hb = dt_s > 0 ? (double)(now->recv - prev->recv) / dt_s : 0;
    fprintf(f, "t=%.0fs conns=%llu/%d hb/s=%.1f rtt p50=%.2fms p99=%.2fms errors=%llu\n", t_s,
            (unsigned long long)now->active, target, hb, ms(stats_percentile(now->rtt, 0.50)),
            ms(stats_percentile(now->rtt, 0.99)), (unsigned long long)now->errors);
    fflush(f);
}

void stats_print_summary(FILE *f, struct stats *s, double elapsed_s)
{
    uint64_t msgs = s->sent + s->recv;
    fprintf(f, "---- summary (%.1f s) ----\n", elapsed_s);
    fprintf(f, "connections ok=%llu failed=%llu\n", (unsigned long long)s->conn_ok,
            (unsigned long long)s->conn_fail);
    fprintf(f, "messages sent=%llu received=%llu execs=%llu errors=%llu\n",
            (unsigned long long)s->sent, (unsigned long long)s->recv, (unsigned long long)s->execs,
            (unsigned long long)s->errors);
    fprintf(f, "throughput %.1f msg/s\n", elapsed_s > 0 ? (double)msgs / elapsed_s : 0);
    fprintf(f, "connect p50=%.2fms p95=%.2fms p99=%.2fms\n", ms(stats_percentile(s->connect, 0.50)),
            ms(stats_percentile(s->connect, 0.95)), ms(stats_percentile(s->connect, 0.99)));
    fprintf(f, "rtt p50=%.2fms p95=%.2fms p99=%.2fms max=%.2fms\n",
            ms(stats_percentile(s->rtt, 0.50)), ms(stats_percentile(s->rtt, 0.95)),
            ms(stats_percentile(s->rtt, 0.99)), ms(stats_percentile(s->rtt, 1.0)));
    fflush(f);
}

void stats_csv_header(FILE *f)
{
    fputs("t_s,conns,target,recv_per_s,rtt_n,rtt_p50_ms,rtt_p99_ms,rtt_max_ms,errors,conn_fail,"
          "execs\n",
          f);
}

void stats_csv_row(FILE *f, struct stats *now, struct stats *prev, double t_s, double dt_s,
                   int target)
{
    static _Atomic uint64_t d[STATS_BUCKETS];
    for (int i = 0; i < STATS_BUCKETS; i++)
        atomic_store(&d[i], atomic_load(&now->rtt[i]) - atomic_load(&prev->rtt[i]));
    double rate = dt_s > 0 ? (double)(now->recv - prev->recv) / dt_s : 0;
    fprintf(f, "%.1f,%llu,%d,%.1f,%llu,%.3f,%.3f,%.3f,%llu,%llu,%llu\n", t_s,
            (unsigned long long)now->active, target, rate, (unsigned long long)stats_count(d),
            ms(stats_percentile(d, 0.50)), ms(stats_percentile(d, 0.99)),
            ms(stats_percentile(d, 1.0)), (unsigned long long)now->errors,
            (unsigned long long)now->conn_fail, (unsigned long long)now->execs);
    fflush(f);
}
