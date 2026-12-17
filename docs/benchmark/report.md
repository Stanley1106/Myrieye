# Myrieye load test results

```
date: 2026-12-17T11:43:21Z
commit: cd01e61
kernel: Linux 6.6.114.1-microsoft-standard-WSL2
cpu: AMD Ryzen 9 5900HX with Radeon Graphics x 16
memory: 7.5 GiB
workers: 4  heartbeat_ms: 1000  duration_s: 30  exec_rounds: 5
```

| agents | connected | failed | all online (ms) | msg/s | rtt p50 | rtt p99 | rtt max | exec --all p50 (ms) | exec --all max | complete rounds | server RSS (KiB) | server CPU (s) | errors |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 100 | 100 | 0 | 130 | 232.2 | 0.19 | 0.38 | 2.05 | 19 | 37 | 5 | 43684 | 0.28 | 0 |
| 500 | 500 | 0 | 370 | 1155.0 | 0.19 | 0.38 | 98.30 | 40 | 63 | 5 | 62616 | 1.56 | 0 |
| 1000 | 1000 | 0 | 480 | 2306.0 | 0.19 | 0.77 | 57.34 | 76 | 86 | 5 | 80792 | 2.93 | 0 |

Latencies are in milliseconds. Heartbeat percentiles are bucket upper bounds (at most about 19% above the true value); see docs/BENCHMARK.md.

![rtt-p99.svg](rtt-p99.svg)

![throughput.svg](throughput.svg)

![latency-by-level.svg](latency-by-level.svg)
