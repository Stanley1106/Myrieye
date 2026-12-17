#!/usr/bin/env bash
# Load test: for each level N, starts a fresh server, simulates N agents for D seconds, runs
# `myrieye-ctl exec --all` R times while they are connected, and records the results.
#
#   tools/bench.sh [-o DIR] [-l "100 500 1000"] [-d SECONDS] [-w WORKERS] [-i HB_MS] [-r ROUNDS]
#
# Output in DIR (default bench-out/<time>): summary.csv (one row per level), sim-N.csv (one row
# per second), sim-N.out, exec-N.csv, env.txt, server-N.log, and the charts and report.md from
# tools/bench_plot.py. Run `make` first.
set -u

OUT=bench-out/$(date +%Y%m%d-%H%M%S)
LEVELS="100 500 1000"
DURATION=30
WORKERS=4
HB_MS=1000
ROUNDS=5

usage()
{
    sed -n '2,8p' "$0" | sed 's/^# \{0,1\}//'
    exit "${1:-1}"
}

while getopts "o:l:d:w:i:r:h" opt; do
    case $opt in
    o) OUT=$OPTARG ;;
    l) LEVELS=$OPTARG ;;
    d) DURATION=$OPTARG ;;
    w) WORKERS=$OPTARG ;;
    i) HB_MS=$OPTARG ;;
    r) ROUNDS=$OPTARG ;;
    h) usage 0 ;;
    *) usage ;;
    esac
done

BIN=${BUILD:-build}/bin
for b in myrieyed myrieye-agent myrieye-ctl; do
    [ -x "$BIN/$b" ] || { echo "missing $BIN/$b: run make first" >&2; exit 1; }
done
for n in $LEVELS; do
    [ "$n" -ge 1 ] && [ "$n" -le 4096 ] 2>/dev/null || { echo "bad level: $n" >&2; exit 1; }
done
[ "$DURATION" -ge 10 ] 2>/dev/null || { echo "duration must be at least 10 s" >&2; exit 1; }

mkdir -p "$OUT" || exit 1
MAX=$(printf '%s\n' $LEVELS | sort -n | tail -1)
python3 tools/provision.py "$OUT/pki" --sim "$MAX" >/dev/null || exit 1
export MYRIEYE_CERT=$OUT/pki/server.pem MYRIEYE_KEY=$OUT/pki/server.key
export MYRIEYE_CA=$OUT/pki/ca.pem

PORT=$((20000 + $$ % 20000))
SHM=/myrieye-bench-$$
SOCK=$OUT/ctl.sock
SRV_PID=
SIM_PID=

ctl()
{
    "$BIN/myrieye-ctl" -s "$SOCK" "$@"
}

stop_all()
{
    [ -n "$SIM_PID" ] && kill -TERM "$SIM_PID" 2>/dev/null && wait "$SIM_PID" 2>/dev/null
    [ -n "$SRV_PID" ] && kill -INT -- "-$SRV_PID" 2>/dev/null && wait "$SRV_PID" 2>/dev/null
    SIM_PID=
    SRV_PID=
    rm -f "/dev/shm$SHM" "$SOCK"
}
trap 'stop_all; exit 130' INT TERM

now_ms()
{
    echo $(($(date +%s%N) / 1000000))
}

{
    echo "date: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "commit: $(git rev-parse --short HEAD 2>/dev/null || echo unknown)"
    echo "kernel: $(uname -sr)"
    echo "cpu: $(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2- | sed 's/^ *//') x $(nproc)"
    echo "memory: $(awk '/MemTotal/ {printf "%.1f GiB", $2 / 1048576}' /proc/meminfo)"
    echo "workers: $WORKERS  heartbeat_ms: $HB_MS  duration_s: $DURATION  exec_rounds: $ROUNDS"
} >"$OUT/env.txt"

echo "n,workers,hb_ms,duration_s,conn_ok,conn_fail,ramp_ms,msg_per_s,rtt_p50_ms,rtt_p95_ms,"\
"rtt_p99_ms,rtt_max_ms,exec_all_p50_ms,exec_all_max_ms,exec_all_ok_rounds,server_rss_kb,"\
"server_cpu_s,sim_errors" >"$OUT/summary.csv"

for N in $LEVELS; do
    echo "== $N agents"
    MYRIEYE_KEYS=$OUT/pki/hosts.tsv setsid "$BIN/myrieyed" -p "$PORT" -w "$WORKERS" -n "$SHM" \
        -s "$SOCK" -a "$OUT/audit-$N.log" -g "$OUT/tags.tsv" -i "$HB_MS" \
        2>"$OUT/server-$N.log" &
    SRV_PID=$!
    for _ in $(seq 50); do
        ctl stats >/dev/null 2>&1 && break
        sleep 0.1
    done

    t0=$(now_ms)
    MYRIEYE_KEYS=$OUT/pki/sim.tsv "$BIN/myrieye-agent" -H 127.0.0.1 -p "$PORT" --sim "$N" \
        --duration "$DURATION" --hb-ms "$HB_MS" --csv "$OUT/sim-$N.csv" \
        >"$OUT/sim-$N.out" 2>"$OUT/sim-$N.log" &
    SIM_PID=$!
    ramp=-1
    for _ in $(seq 600); do
        online=$(ctl stats 2>/dev/null | awk '$1 == "hosts_online" {print $2}')
        if [ "${online:-0}" = "$N" ]; then
            ramp=$(($(now_ms) - t0))
            break
        fi
        sleep 0.1
    done
    [ "$ramp" -ge 0 ] || echo "   warning: only ${online:-0}/$N agents came online" >&2

    # Commands to every host while the heartbeat load runs: the latency an operator sees.
    echo "round,ms,done" >"$OUT/exec-$N.csv"
    for r in $(seq "$ROUNDS"); do
        s=$(now_ms)
        done_rows=$(ctl exec --all --timeout 30000 echo bench 2>/dev/null |
            awk 'NR > 1 && $4 == "DONE"' | wc -l)
        echo "$r,$(($(now_ms) - s)),$done_rows" >>"$OUT/exec-$N.csv"
        sleep 1
    done

    # Server footprint (master plus workers) near the end of the run.
    rss=$(ps -o rss= -g "$SRV_PID" | awk '{s += $1} END {print s + 0}')
    cpu=$(for p in $(ps -o pid= -g "$SRV_PID"); do cat "/proc/$p/stat" 2>/dev/null; done |
        awk -v hz="$(getconf CLK_TCK)" '{sub(/^.*\) /, ""); s += $12 + $13} END {printf "%.2f", s / hz}')
    wait "$SIM_PID"
    SIM_PID=
    kill -INT -- "-$SRV_PID" 2>/dev/null
    wait "$SRV_PID" 2>/dev/null
    SRV_PID=
    rm -f "/dev/shm$SHM" "$SOCK"

    sum=$OUT/sim-$N.out
    conn=$(sed -n 's/^connections ok=\([0-9]*\) failed=\([0-9]*\).*/\1,\2/p' "$sum")
    tput=$(sed -n 's/^throughput \([0-9.]*\) msg\/s/\1/p' "$sum")
    rtt=$(sed -n 's/^rtt p50=\([0-9.]*\)ms p95=\([0-9.]*\)ms p99=\([0-9.]*\)ms max=\([0-9.]*\)ms/\1,\2,\3,\4/p' "$sum")
    errs=$(sed -n 's/^messages .* errors=\([0-9]*\)/\1/p' "$sum")
    execs=$(tail -n +2 "$OUT/exec-$N.csv" | cut -d, -f2 | sort -n)
    p50=$(echo "$execs" | awk '{v[NR] = $1} END {print v[int((NR + 1) / 2)]}')
    emax=$(echo "$execs" | tail -1)
    eok=$(tail -n +2 "$OUT/exec-$N.csv" | awk -F, -v n="$N" '$3 == n' | wc -l)
    echo "$N,$WORKERS,$HB_MS,$DURATION,${conn:-0,0},$ramp,${tput:-0},${rtt:-0,0,0,0},$p50,$emax,$eok,$rss,$cpu,${errs:-0}" \
        >>"$OUT/summary.csv"
    echo "   online in ${ramp} ms, rtt p99 $(echo "$rtt" | cut -d, -f3) ms, exec --all p50 ${p50} ms"
done

python3 tools/bench_plot.py "$OUT" || exit 1
echo "results: $OUT/report.md"
