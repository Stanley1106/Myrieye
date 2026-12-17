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
    raw_peer_open
    peer_read 7
    peer_close
    assert_eq "$PEER_EOF" 1 "silent peer closed within 7 s"
    assert_eq "$PEER_OUT" "" "no bytes sent to a silent peer"
    stop_server
}

# Peers that drip a HELLO body one byte at a time are still readable when the HELLO timeout
# sweep closes them, so close and read events for one connection land in the same batch.
case_close_during_event_batch()
{
    start_server -w 1 || return
    local i pids=()
    for i in $(seq 50); do
        (
            peer_open || exit 0
            # HELLO header announcing a 512-byte body; the body never completes in time
            printf '\x4d\x59\x01\x00\x00\x01\x00\x00\x00\x00\x00\x01\x00\x00\x02\x00\x00\x00\x00\x00' >&3
            for _ in $(seq 700); do
                printf x >&3 2>/dev/null || exit 0
                sleep 0.01
            done
            peer_close
        ) &
        pids+=($!)
    done
    wait "${pids[@]}"
    kill -0 "$SRV_PID" 2>/dev/null || fail "server died"
    grep -q "worker .* died" "$TMP/server.log" && fail "worker died: $(grep died "$TMP/server.log")"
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

case_exec_batch_all_or_nothing()
{
    start_server -w 2 -i 500 || return
    two_agents
    stop_agents
    wait_log "$TMP/server.log" 'offline host_id=2' 3 || fail "agents did not go offline"
    local i
    for i in $(seq 64); do
        ctl exec 2 --async true >/dev/null || fail "queue task $i for host 2"
    done
    ctl exec 1,2 --async echo both >/dev/null 2>&1
    assert_eq "$?" 2 "exec to a full host fails"
    assert_eq "$(ctl tasks 1 | tail -n +2 | wc -l)" 0 "tasks created for host 1"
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
    "$BIN/myrieye-agent" -H 127.0.0.1 -p "$PORT" --sim 100 --duration 5 \
        --hb-ms 500 --csv "$TMP/sim.csv" >"$TMP/sim.out" 2>>"$TMP/agent-sim.log" &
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
    head -1 "$TMP/sim.csv" | grep -q '^t_s,conns,target,' || fail "csv header"
    [ "$(tail -n +2 "$TMP/sim.csv" | wc -l)" -ge 4 ] || fail "csv rows: $(cat "$TMP/sim.csv")"
    tail -1 "$TMP/sim.csv" | awk -F, '$2 == 100 && $3 == 100 && $4 > 0' | grep -q . ||
        fail "last csv row: $(tail -1 "$TMP/sim.csv")"
    stop_server
}

# online_count: hosts shown online by ctl.
online_count()
{
    ctl hosts | tail -n +2 | grep -c ' online '
}

# wait_online <n> <seconds>
wait_online()
{
    local i
    for i in $(seq $(($2 * 10))); do
        [ "$(online_count)" = "$1" ] && return 0
        sleep 0.1
    done
    return 1
}

# exec --all with large commands: the master must keep draining results while it dispatches,
# or master and worker block on each other's full socket buffers.
case_exec_all_large_no_ipc_stall()
{
    start_server -w 1 -i 2000 || return
    "$BIN/myrieye-agent" -H 127.0.0.1 -p "$PORT" --sim 600 --duration 60 \
        >"$TMP/sim.out" 2>>"$TMP/agent-sim.log" &
    AGENT_PIDS="$AGENT_PIDS $!"
    wait_online 600 20 || fail "sim agents online: $(online_count)"
    local cmd i execs=0
    cmd="echo $(head -c 4000 /dev/zero | tr '\0' x)"
    ctl exec --all --async "$cmd" >/dev/null || fail "exec --all"
    for i in $(seq 150); do
        execs=$(ctl stats | awk '$1 == "execs" {print $2}')
        [ "$execs" = 600 ] && break
        sleep 0.1
    done
    assert_eq "$execs" 600 "results within 15 s"
    grep -q 'cannot reach worker' "$TMP/server.log" && fail "dispatch dropped"
    stop_server
}

case_worker_respawn()
{
    start_server -w 4 -i 500 || return
    "$BIN/myrieye-agent" -H 127.0.0.1 -p "$PORT" --sim 20 --duration 30 \
        --hb-ms 300 >"$TMP/sim.out" 2>>"$TMP/agent-sim.log" &
    local sim=$!
    AGENT_PIDS="$AGENT_PIDS $sim"
    wait_online 20 5 || fail "sim agents did not come online"
    local victim
    victim=$(pgrep -P "$SRV_PID" | head -1)
    kill -9 "$victim"
    local i n=0
    for i in $(seq 30); do
        n=$(pgrep -g "$SRV_PID" | grep -vx "$victim" | wc -l)
        [ "$n" = 5 ] && break
        sleep 0.1
    done
    assert_eq "$n" 5 "processes after respawn"
    wait_online 20 10 || fail "online after respawn: $(online_count)"
    grep -q 'worker .* died' "$TMP/server.log" || fail "no worker death logged"
    stop_server
}

case_worker_death_fails_task()
{
    start_server -w 2 -i 500 || return
    start_agent it-a
    wait_log "$TMP/server.log" 'HELLO machine_id=it-a' 3 || fail "it-a did not register"
    local id owner
    id=$(ctl exec 1 --async sleep 5 | awk 'NR == 2 {print $1}')
    wait_state "$id" '^SENT$' 2 || fail "task $id not sent"
    owner=$(grep 'HELLO machine_id=it-a' "$TMP/server.log" | sed -n 's/.* pid=\([0-9]*\) .*/\1/p')
    kill -9 "$owner"
    wait_state "$id" '^FAILED$' 3 || fail "task $id: $(ctl task "$id")"
    ctl task "$id" | grep -q WORKER_DIED || fail "error of task $id: $(ctl task "$id")"
    stop_server
}

case_duplicate_machine_takeover()
{
    start_server -w 2 -i 500 || return
    start_agent it-dup
    wait_log "$TMP/server.log" 'HELLO machine_id=it-dup' 3 || fail "first it-dup did not register"
    local first=$AGENT_PID
    "$BIN/myrieye-agent" -H 127.0.0.1 -p "$PORT" --machine-id it-dup \
        2>>"$TMP/agent-it-dup-2.log" &
    AGENT_PIDS="$AGENT_PIDS $!"
    wait_log "$TMP/agent-it-dup.log" 'reconnecting' 5 || fail "older agent was not taken over"
    # the hosts table shows hostnames, so count rows: both agents share one slot
    assert_eq "$(ctl hosts | tail -n +2 | wc -l)" 1 "rows for it-dup"
    wait_online 1 3 || fail "it-dup not online"
    kill "$first" 2>/dev/null
    stop_server
}

case_restart_after_sigkill()
{
    start_server -w 2 || return
    kill -KILL -- "-$SRV_PID"
    wait "$SRV_PID" 2>/dev/null
    SRV_PID=
    [ -e "/dev/shm$SHM" ] && [ -S "$SOCK" ] || fail "expected stale ipc after kill -9"
    start_server -w 2 || return
    ctl hosts >/dev/null || fail "hosts after restart"
    grep -q 'stale' "$TMP/server.log" || fail "no stale-ipc warning"
    stop_server
    assert_eq "$SRV_STATUS" 0 "exit status"
    assert_no_ipc
}

case_refuses_second_server()
{
    start_server -w 2 || return
    timeout 3 "$BIN/myrieyed" -p "$((PORT + 1))" -n "$SHM" -s "$SOCK" -a "$AUDIT" \
        2>>"$TMP/server2.log"
    assert_eq "$?" 1 "second server exit code"
    ctl hosts >/dev/null || fail "first server broken by the second"
    stop_server
}

case_oversize_frame_closed()
{
    start_server -w 2 || return
    peer_open
    printf '\x4d\x59\x01\x00\x00\x02\x00\x00\x00\x00\x00\x01\x00\x20\x00\x00\x00\x00\x00\x00' >&3
    peer_read 1
    peer_close
    assert_eq "$PEER_EOF" 1 "oversize frame closed within 1 s"
    ctl hosts >/dev/null || fail "hosts after an oversize frame"
    stop_server
}

case_sigint_process_group()
{
    start_server -w 4 -i 500 || return
    start_agent it-a
    wait_log "$TMP/server.log" 'HELLO machine_id=it-a' 3 || fail "it-a did not register"
    ctl exec 1 true >/dev/null || fail "exec before shutdown"
    stop_server
    assert_eq "$SRV_STATUS" 0 "exit status"
    assert_no_ipc
    assert_eq "$(grep -c $'\tDONE\t' "$AUDIT")" 1 "audit DONE lines"
}

case_double_sigint()
{
    start_server -w 4 -i 500 || return
    "$BIN/myrieye-agent" -H 127.0.0.1 -p "$PORT" --sim 50 --duration 30 \
        --hb-ms 200 >/dev/null 2>>"$TMP/agent-sim.log" &
    AGENT_PIDS="$AGENT_PIDS $!"
    wait_online 50 5 || fail "sim agents did not come online"
    local t0=$SECONDS
    kill -INT -- "-$SRV_PID"
    sleep 0.1
    kill -INT -- "-$SRV_PID" 2>/dev/null
    wait "$SRV_PID"
    SRV_STATUS=$?
    SRV_PID=
    [ $((SECONDS - t0)) -le 2 ] || fail "shutdown took $((SECONDS - t0)) s"
    assert_eq "$SRV_STATUS" 0 "exit status"
    assert_no_ipc
}

case_install_tree()
{
    local root=$TMP/root san=
    [ "$BUILD" = build/san ] && san=SAN=1
    make -s install DESTDIR="$root" $san >/dev/null || fail "make install"
    local f
    for f in usr/local/bin/myrieyed usr/local/bin/myrieye-agent usr/local/bin/myrieye-ctl \
        usr/local/lib/libmyrieye.so usr/local/lib/systemd/system/myrieye-agent.service \
        etc/myrieye/agent.env.example; do
        [ -e "$root/$f" ] || fail "missing $f"
    done
    assert_eq "$(stat -c %a "$root/etc/myrieye/agent.env.example")" 600 "env example mode"
    readelf -d "$root/usr/local/bin/myrieye-agent" | grep -q 'RUNPATH.*\$ORIGIN/../lib' ||
        fail "agent RUNPATH"
    LD_LIBRARY_PATH= "$root/usr/local/bin/myrieye-ctl" -h >/dev/null || fail "installed ctl runs"
    grep -q '^ExecStart=/usr/local/bin/myrieye-agent ' \
        "$root/usr/local/lib/systemd/system/myrieye-agent.service" || fail "unit ExecStart"
    make -s uninstall DESTDIR="$root" $san >/dev/null || fail "make uninstall"
    [ -z "$(find "$root" -type f)" ] || fail "left after uninstall: $(find "$root" -type f)"
}

case_file_upload()
{
    start_server -w 2 -i 500 || return
    start_agent it-upload
    wait_log "$TMP/server.log" 'HELLO machine_id=it-upload' 3 || fail "agent did not register"
    "$BUILD/tests/upload_peer" "$SOCK" "$TMP" || fail "upload peer failed"
    local i
    for i in $(seq 30); do
        compgen -G "$TMP/.myrieye-*" >/dev/null || break
        sleep 0.1
    done
    compgen -G "$TMP/.myrieye-*" >/dev/null && fail "temporary upload file leaked"
    [ -f "$TMP/empty" ] && [ ! -s "$TMP/empty" ] || fail "empty upload missing"
    [ ! -e "$TMP/cancelled" ] || fail "cancelled destination published"
    [ ! -e "$TMP/disconnected" ] || fail "disconnected destination published"
    stop_server
}

case_cli_upload()
{
    start_server -w 2 -i 500 || return
    start_agent it-cli-upload
    wait_log "$TMP/server.log" 'HELLO machine_id=it-cli-upload' 3 || fail "agent did not register"
    local src="$TMP/local binary" dst="$TMP/remote binary" i
    local script_src="$TMP/fix.sh" script_dst="$TMP/fix.remote.sh"
    printf '#!/bin/sh\necho hi\n' > "$script_src"
    chmod 755 "$script_src"
    ctl upload 1 "$script_src" "$script_dst" >/dev/null || fail "executable upload failed"
    assert_eq "$(stat -c %a "$script_dst")" 755 "uploaded script mode"
    ctl exec 1 "$script_dst" | grep -qx hi || fail "uploaded script did not execute"
    ctl upload 1 --mode 0644 "$script_src" "$TMP/fix.mode" >/dev/null ||
        fail "mode override upload failed"
    assert_eq "$(stat -c %a "$TMP/fix.mode")" 644 "mode override"
    ctl upload 1 --mode 0888 "$script_src" "$TMP/fix.bad" >/dev/null 2>&1
    assert_eq "$?" 1 "invalid mode rejected"
    head -c 65553 /dev/urandom > "$src"
    ctl upload 1 "$src" "$dst" > "$TMP/upload.out" || fail "CLI upload failed"
    cmp -s "$src" "$dst" || fail "uploaded contents differ"
    grep -q 'Uploaded 65553 bytes' "$TMP/upload.out" || fail "missing upload summary"
    # Replace an existing file, then replace it with an empty file.
    printf 'replacement\000bytes' > "$src"
    ctl upload 1 "$src" "$dst" >/dev/null || fail "overwrite failed"
    cmp -s "$src" "$dst" || fail "replacement contents differ"
    : > "$src"
    ctl upload 1 "$src" "$dst" >/dev/null || fail "empty upload failed"
    [ -f "$dst" ] && [ ! -s "$dst" ] || fail "empty destination incorrect"

    ctl upload 0 "$src" "$dst" >/dev/null 2>&1
    assert_eq "$?" 1 "invalid host ID"
    ctl upload 1 "$src" >/dev/null 2>&1
    assert_eq "$?" 1 "missing destination argument"
    ctl upload 1 "$TMP/missing-source" "$dst" >/dev/null 2>&1
    assert_eq "$?" 4 "missing local file"
    ctl upload 1 "$TMP" "$dst" >/dev/null 2>&1
    assert_eq "$?" 4 "directory source rejected"
    mkfifo "$TMP/upload-fifo"
    timeout 3 "$BIN/myrieye-ctl" -s "$SOCK" upload 1 "$TMP/upload-fifo" "$dst" >/dev/null 2>&1
    assert_eq "$?" 4 "FIFO source rejected without blocking"
    ctl upload 999 "$src" "$dst" >/dev/null 2>&1
    assert_eq "$?" 2 "unknown host"
    ctl upload 1 "$src" "$TMP/missing-directory/dst" >/dev/null 2>&1
    assert_eq "$?" 2 "remote begin failure"
    # Rename over a directory fails at FINISH; the agent must remove the temp file.
    ctl upload 1 "$src" "$TMP" >/dev/null 2>&1
    assert_eq "$?" 2 "remote finish failure"
    for i in $(seq 30); do
        compgen -G "$TMP/.myrieye-*" >/dev/null || break
        sleep 0.1
    done
    compgen -G "$TMP/.myrieye-*" >/dev/null && fail "temporary upload file leaked"
    stop_server
}

case_tags_and_exec_by_tag()
{
    start_server -w 2 -i 500 || return
    two_agents
    ctl tag 1 lab && ctl tag 2 web && ctl tag 2 lab || fail "tag commands"
    ctl tag 2 lab || fail "adding a tag twice"
    ctl tags | grep -qE '^1 +lab$' || fail "tags: $(ctl tags)"
    ctl tags | grep -qE '^2 +web,lab$' || fail "tags: $(ctl tags)"
    assert_eq "$(ctl tags web | tail -n +2 | awk '{print $1}')" 2 "tags web"
    assert_eq "$(ctl hosts --tag web | tail -n +2 | wc -l)" 1 "hosts --tag web rows"
    assert_eq "$(ctl hosts --tag web | tail -n +2 | awk '{print $1}')" 2 "hosts --tag web id"
    assert_eq "$(ctl exec --tag lab echo hi | tail -n +2 | awk '$4 == "DONE"' | wc -l)" 2 \
        "exec --tag lab DONE rows"
    ctl exec --tag web echo only-b | grep -qx only-b || fail "single-host exec --tag"
    ctl exec --tag nobody echo x >/dev/null 2>&1
    assert_eq "$?" 2 "exec --tag with no hosts"
    ctl untag 1 lab || fail "untag"
    ctl untag 1 lab 2>/dev/null
    assert_eq "$?" 2 "untag a missing tag"
    ctl tag 1 'bad tag' 2>/dev/null
    assert_eq "$?" 1 "invalid tag"
    ctl tag 99 lab 2>/dev/null
    assert_eq "$?" 2 "unknown host"
    grep -qP '^it-b\tweb,lab$' "$TAGS" || fail "tags file: $(cat "$TAGS")"
    grep -q '^it-a' "$TAGS" && fail "untagged machine still saved"
    # Tags belong to the machine: they survive a server restart and the agent reconnecting.
    stop_server
    start_server -w 2 -i 500 || return
    wait_cmd 10 '^[12] +web,lab$' ctl tags || fail "tags after restart: $(ctl tags)"
    stop_server
}

case_alerts_fire_and_resolve()
{
    start_server -w 2 -i 500 -A cpu=0:1 -A offline=1 -A mem=off -A disk=off || return
    start_agent it-a
    wait_log "$TMP/server.log" 'HELLO machine_id=it-a' 3 || fail "it-a did not register"
    wait_cmd 5 ' cpu +FIRING ' ctl alerts || fail "cpu alert: $(ctl alerts)"
    grep -q 'alert FIRING id=1 host_id=1 host=.* cpu=' "$TMP/server.log" || fail "no FIRING log"
    stop_agents
    wait_cmd 5 ' offline +FIRING ' ctl alerts || fail "offline alert: $(ctl alerts)"
    ctl alerts | grep -qE ' cpu +FIRING ' || fail "cpu alert changed while offline"
    start_agent it-a
    wait_cmd 8 ' offline +RESOLVED ' ctl alerts || fail "offline not resolved: $(ctl alerts)"
    assert_eq "$(ctl alerts 1 | tail -n +2 | wc -l)" 2 "alerts for host 1"
    assert_eq "$(ctl alerts 2 | tail -n +2 | wc -l)" 0 "alerts for host 2"
    stop_server
    "$BIN/myrieyed" -n "$SHM" -s "$SOCK" -A gpu=1:1 2>"$TMP/bad-rule.log"
    assert_eq "$?" 2 "server exit code for a bad alert rule"
    grep -q 'bad alert rule' "$TMP/bad-rule.log" || fail "bad rule message"
}

case_tls_keylog()
{
    start_server -w 1 || return
    start_agent it-a
    wait_log "$TMP/server.log" 'HELLO machine_id=it-a' 3 || fail "agent did not register"
    stop_agents
    stop_server
    [ -e "$TMP/keylog" ] && fail "key log written without MYRIEYE_KEYLOG"
    : >"$TMP/server.log"
    MYRIEYE_KEYLOG="$TMP/keylog" start_server -w 1 || return
    start_agent it-a
    wait_log "$TMP/server.log" 'HELLO machine_id=it-a' 3 || fail "agent did not register with key log"
    stop_agents
    stop_server
    grep -q '^CLIENT_HANDSHAKE_TRAFFIC_SECRET ' "$TMP/keylog" || fail "no TLS secrets in key log"
    assert_eq "$(stat -c %a "$TMP/keylog")" 600 "key log mode"
    grep -q 'MYRIEYE_KEYLOG' "$TMP/server.log" || fail "no key log warning"
    rm -f "$TMP/keylog"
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
    rm -f "/dev/shm$SHM" "$SOCK" "$TAGS"
    if cat "$TMP"/*.log 2>/dev/null | grep -qE 'AddressSanitizer|LeakSanitizer|runtime error'; then
        fail "sanitizer report in a server or agent log"
        grep -hE "ERROR: AddressSanitizer|^    #[0-3] " "$TMP"/*.log | head -6 >&2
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
