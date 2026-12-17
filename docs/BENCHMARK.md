# Load testing

How to measure Myrieye under load and how to read the numbers. The results themselves are
generated, not committed: run the tools below and put the report you get into the course
report.

## Run it

```bash
sudo apt install build-essential libssl-dev openssl python3
make
tools/bench.sh                              # 100, 500 and 1000 agents, 30 s each
tools/bench.sh -l "100 2000" -d 60 -w 8     # other levels, duration, worker count
tools/bench.sh -l "50 200" -d 10 -r 2       # quick check, about 25 s
```

Options: `-l` levels, `-d` seconds per level (at least 10), `-w` server workers, `-i`
heartbeat interval in ms, `-r` `exec --all` rounds, `-o` output directory. The script
provisions its own throwaway keys, so it never touches `pki/`.

Each level starts a fresh server, so one level cannot slow down the next. Output, in
`bench-out/<time>/`:

| File | Contents |
|---|---|
| `summary.csv` | one row per level |
| `sim-N.csv` | one row per second: connections, messages/s, heartbeat p50/p99/max for that second |
| `exec-N.csv` | time of each `exec --all` round and how many hosts finished |
| `env.txt` | date, commit, kernel, CPU model and count, memory, settings |
| `report.md` | the summary table and the three charts below |
| `rtt-p99.svg`, `throughput.svg`, `latency-by-level.svg` | charts (plain SVG, open in a browser) |

## What is measured

- **Concurrency:** `myrieye-agent --sim N` runs N threads, each a full agent with its own TLS
  connection, HELLO and heartbeats. `all online (ms)` is how long until the server lists N hosts
  online.
- **Heartbeat round trip:** each simulated agent sends a heartbeat every interval and times the
  ack. This is the steady background load of a management server.
- **Command latency (`exec --all`):** while the heartbeats run, the script sends one command to
  every host and times `myrieye-ctl` until every result is back. This is the number an
  operator feels: "how long does it take to run something on all N machines".
- **Throughput:** messages the agents received per second.
- **Server footprint:** resident memory of the master plus workers near the end of each level,
  and their CPU seconds.

## Reading the numbers honestly

- **Open loop, no coordinated omission.** Heartbeats are sent on a fixed schedule, not "after
  the previous reply". A closed-loop client that waits for each reply sends fewer requests
  exactly when the server is slow, so it under-counts the slow cases and its high percentiles
  look better than they are (Gil Tene's "coordinated omission"). A schedule-driven load does
  not have this bias.
- **Histogram precision.** Latencies are recorded in a log-linear histogram (4 buckets per
  power of two) and reported as the bucket's upper bound, so a percentile can read up to
  about 19% high, never low. That keeps the hot path lock-free across 1000 threads.
- **Same machine.** By default the agents and the server share one machine and the loopback
  interface; the simulator's own CPU use competes with the server. Say so in the report, or
  run the simulator from a second machine with `-H`.
- **Runs vary.** Load numbers change between runs on the same machine. Report the
  environment from `env.txt`, run each level at least twice, and describe the shape (how p99
  grows with N, whether every round completed) rather than single digits.
- **Per-second rows.** The p50/p99 in `sim-N.csv` cover only that second, so a slow second
  shows up instead of being averaged into the whole run.

## Checklist for the report

1. Hardware and OS (`env.txt`), server workers, heartbeat interval.
2. The summary table for 100, 500 and 1000 agents: all connected, no errors.
3. `rtt-p99.svg` and `latency-by-level.svg`, with a sentence on how latency grows with N.
4. `exec --all` latency per level: the operator-facing number.
5. The limits above (same machine, histogram precision) in one short paragraph.
