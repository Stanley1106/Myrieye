#ifndef MYRIEYE_AGENT_STATS_H
#define MYRIEYE_AGENT_STATS_H

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>

/* Log-linear latency histogram: 4 buckets per power of two, from 1 µs to beyond 2^40 µs. */
#define STATS_BUCKETS 160

struct stats {
    _Atomic uint64_t conn_ok, conn_fail, active, sent, recv, errors, execs;
    _Atomic uint64_t rtt[STATS_BUCKETS], connect[STATS_BUCKETS];
};

int stats_bucket(uint64_t us);
uint64_t stats_bucket_upper(int b); /* largest value that lands in bucket b */
void stats_record(_Atomic uint64_t *hist, uint64_t us);
/* Upper bound of the bucket holding the p-th fraction (0..1) of samples, µs; 0 if empty. */
uint64_t stats_percentile(_Atomic uint64_t *hist, double p);
uint64_t stats_count(_Atomic uint64_t *hist);
void stats_snapshot(struct stats *dst, struct stats *src);
/* "t=3s conns=100/100 hb/s=200.0 rtt p50=0.21ms p99=1.30ms errors=0" */
void stats_print_tick(FILE *f, struct stats *now, struct stats *prev, double t_s, double dt_s,
                      int target);
void stats_print_summary(FILE *f, struct stats *s, double elapsed_s);
/* Machine-readable ticks for tools/bench.sh. Rates and rtt columns cover only the interval
 * since prev (now minus prev), so each row is that second alone; the other counts are totals. */
void stats_csv_header(FILE *f);
void stats_csv_row(FILE *f, struct stats *now, struct stats *prev, double t_s, double dt_s,
                   int target);

#endif
