#!/usr/bin/env bash
# Integration tests: tests/integration.sh [case...]. Needs a built tree (make integration).
set -u
cd "$(dirname "$0")/.."
. tests/lib.sh
. tests/peer.sh
trap cleanup EXIT

case_server_starts_and_cleans_up()
{
    start_server -w 4 || return
    sleep 0.3
    assert_eq "$(pgrep -g "$SRV_PID" | wc -l)" 5 "process count"
    stop_server
    assert_eq "$SRV_STATUS" 0 "exit status"
    assert_no_ipc
}

case_hello_heartbeat_ack()
{
    start_server -w 2 || return
    peer_open
    peer_send hello 1
    peer_send heartbeat 2
    peer_read 1
    peer_close
    local got=$PEER_OUT
    [[ "$got" =~ 4d\ 59\ 01\ 00\ 80\ 01.*4d\ 59\ 01\ 00\ 80\ 02 ]] ||
        fail "expected HELLO_ACK then HEARTBEAT_ACK, got: $got"
    stop_server
}

case_bad_token_rejected()
{
    start_server -w 2 || return
    peer_open
    peer_send hello 1 wrong-token
    peer_read 3
    peer_close
    local got=$PEER_OUT eof=$PEER_EOF
    [[ "$got" =~ ^\ ?4d\ 59\ 01\ 00\ ff\ ff ]] || fail "expected ERROR frame, got: $got"
    assert_eq "$eof" 1 "connection closed"
    stop_server
}

case_silent_peer_closed()
{
    start_server -w 2 || return
    peer_open
    peer_read 8
    peer_close
    assert_eq "$PEER_EOF" 1 "silent peer closed within 8 s"
    assert_eq "$PEER_OUT" "" "no bytes sent to a silent peer"
    stop_server
}

case_real_agent_registers()
{
    start_server -w 2 -i 500 || return
    start_agent it-a
    wait_log "$TMP/server.log" 'HELLO machine_id=it-a' 3 || fail "server never logged HELLO from it-a"
    stop_agents
    wait_log "$TMP/server.log" 'offline host_id=' 2 || fail "server never logged it-a offline"
    stop_server
}

case_ctl_hosts_and_stats()
{
    start_server -w 2 -i 500 || return
    start_agent it-a
    start_agent it-b
    wait_log "$TMP/server.log" 'HELLO machine_id=it-b' 3 &&
        wait_log "$TMP/server.log" 'HELLO machine_id=it-a' 3 || fail "agents did not register"
    local hosts
    hosts=$(ctl hosts)
    assert_eq "$(echo "$hosts" | tail -n +2 | wc -l)" 2 "host rows"
    echo "$hosts" | grep -q 'it-a\|online' || fail "hosts output: $hosts"
    ctl stats | grep -qE '^hosts_online +2$' || fail "stats: $(ctl stats)"
    "$BIN/myrieye-ctl" -s "$TMP/missing.sock" hosts 2>/dev/null
    assert_eq $? 3 "exit code without a server"
    "$BIN/myrieye-ctl" -s "$SOCK" bogus 2>/dev/null
    assert_eq $? 1 "exit code for a bad command"
    stop_server
}

case_exec_single()
{
    start_server -w 2 -i 500 || return
    two_agents
    local out rc id
    out=$(ctl exec 1 echo hello)
    rc=$?
    assert_eq "$rc" 0 "exec exit code"
    echo "$out" | grep -qx hello || fail "output: $out"
    echo "$out" | grep -q 'exit=0' || fail "summary: $out"
    id=$(echo "$out" | sed -n 's/.*task=\([0-9]*\).*/\1/p')
    for st in QUEUED SENT DONE; do
        grep -qP "^\S+\t$id\t.*\t$st\t" "$AUDIT" || fail "audit has no $st line for task $id"
    done
    stop_server
}

case_exec_timeout()
{
    start_server -w 2 -i 500 || return
    two_agents
    local out rc id
    out=$(ctl exec 1 --timeout 300 sleep 5)
    rc=$?
    assert_eq "$rc" 4 "exec exit code"
    id=$(echo "$out" | sed -n 's/.*task=\([0-9]*\).*/\1/p')
    ctl task "$id" | grep -qE 'TIMEOUT|timed_out' || fail "task $id: $(ctl task "$id")"
    stop_server
}

case_exec_offline_queued()
{
    start_server -w 2 -i 500 || return
    two_agents
    kill -TERM "$AGENT_B"
    wait "$AGENT_B" 2>/dev/null
    wait_log "$TMP/server.log" 'offline host_id=2' 3 || fail "it-b did not go offline"
    local out id
    out=$(ctl exec 2 --async echo later)
    id=$(echo "$out" | awk 'NR == 2 {print $1}')
    assert_eq "$(task_state "$id")" QUEUED "state while offline"
    start_agent it-b
    wait_state "$id" '^DONE$' 3 || fail "task $id: $(ctl task "$id")"
    ctl task "$id" | grep -qx later || fail "output of task $id"
    stop_server
}

case_exec_batch()
{
    start_server -w 2 -i 500 || return
    two_agents
    local out
    out=$(ctl exec --all uname)
    assert_eq "$?" 0 "batch exit code"
    assert_eq "$(echo "$out" | tail -n +2 | wc -l)" 2 "batch rows"
    assert_eq "$(echo "$out" | tail -n +2 | awk '$4 == "DONE"' | wc -l)" 2 "rows DONE"
    stop_server
}

case_exec_unknown_host()
{
    start_server -w 2 -i 500 || return
    two_agents
    local err
    err=$(ctl exec 99 true 2>&1)
    assert_eq "$?" 2 "exit code"
    echo "$err" | grep -q NO_HOST || fail "stderr: $err"
    stop_server
}

case_ctl_disconnect_while_waiting()
{
    start_server -w 2 -i 500 || return
    two_agents
    timeout 0.5 "$BIN/myrieye-ctl" -s "$SOCK" exec 1 sleep 2
    ctl hosts >/dev/null || fail "hosts after a disconnected waiter"
    sleep 3
    ctl tasks | awk 'NR > 1 && $4 == "DONE" && /sleep 2/' | grep -q . ||
        fail "tasks: $(ctl tasks)"
    stop_server
}

case_sim_100_agents()
{
    start_server -w 4 -i 1000 || return
    "$BIN/myrieye-agent" -H 127.0.0.1 -p "$PORT" -t "$TOKEN" --sim 100 --duration 5 \
        --hb-ms 500 >"$TMP/sim.out" 2>>"$TMP/agent-sim.log" &
    local sim=$! i online=0
    for i in $(seq 30); do
        online=$(ctl hosts | tail -n +2 | grep -c online)
        [ "$online" = 100 ] && break
        sleep 0.1
    done
    assert_eq "$online" 100 "hosts online"
    assert_eq "$(ctl exec --all echo x | tail -n +2 | awk '$4 == "DONE"' | wc -l)" 100 "DONE rows"
    wait "$sim"
    assert_eq "$?" 0 "simulator exit code"
    grep -q 'connections ok=100 failed=0' "$TMP/sim.out" || fail "summary: $(cat "$TMP/sim.out")"
    stop_server
}

ALL=$(declare -F | awk '{print $3}' | sed -n 's/^case_//p')
CASES=${*:-$ALL}
for c in $CASES; do
    if ! declare -F "case_$c" >/dev/null; then
        echo "unknown case: $c" >&2
        exit 1
    fi
done
for c in $CASES; do
    before=$FAILS
    "case_$c"
    stop_agents
    stop_server
    rm -f "/dev/shm$SHM" "$SOCK"
    if cat "$TMP"/*.log 2>/dev/null | grep -qE 'AddressSanitizer|LeakSanitizer|runtime error'; then
        fail "sanitizer report in a server or agent log"
    fi
    if [ "$FAILS" = "$before" ]; then
        printf '%-40s PASS\n' "$c"
    else
        printf '%-40s FAIL\n' "$c"
        for l in "$TMP"/*.log; do
            [ -s "$l" ] && tail -20 "$l" | sed "s|^|    $(basename "$l") | |" >&2
        done
    fi
    rm -f "$TMP"/*.log
done
[ "$FAILS" = 0 ]
