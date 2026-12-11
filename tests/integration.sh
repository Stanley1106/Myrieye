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
