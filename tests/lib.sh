# Helpers for tests/integration.sh. Sourced, not executed.
BUILD=${BUILD:-build}
BIN=$BUILD/bin
MKFRAME=$BUILD/tests/mkframe
PORT=$((20000 + $$ % 20000))
SHM=/myrieye-it-$$
TMP=$(mktemp -d /tmp/myrieye-it.XXXXXX)
python3 tools/provision.py "$TMP/pki" --host it-a --host it-b --host it-dup --host it-peer --host it-upload --host it-cli-upload --sim 600 >/dev/null || exit 1
export MYRIEYE_CERT=$TMP/pki/server.pem MYRIEYE_KEY=$TMP/pki/server.key
export MYRIEYE_CA=$TMP/pki/ca.pem MYRIEYE_KEYS=$TMP/pki/hosts.tsv
TOKEN=$(awk -F '\t' '$1 == "it-peer" {print $2}' "$MYRIEYE_KEYS")
SOCK=$TMP/ctl.sock
AUDIT=$TMP/audit.log
TAGS=$TMP/tags.tsv
SRV_PID=
SRV_STATUS=
FAILS=0

fail()
{
    echo "    FAIL: $*" >&2
    FAILS=$((FAILS + 1))
}

assert_eq()
{
    [ "$1" = "$2" ] || fail "${3:-value}: expected '$2', got '$1'"
}

# start_server [extra myrieyed flags...]: runs the server in its own session (pgid = pid).
start_server()
{
    setsid "$BIN/myrieyed" -p "$PORT" -n "$SHM" -s "$SOCK" -a "$AUDIT" -g "$TAGS" "$@" \
        2>>"$TMP/server.log" &
    SRV_PID=$!
    # wait until the server answers: a stale socket file from a killed server may still exist
    for _ in $(seq 50); do
        "$BIN/myrieye-ctl" -s "$SOCK" stats >/dev/null 2>&1 && return 0
        sleep 0.1
    done
    fail "server did not answer on $SOCK"
    return 1
}

# stop_server: Ctrl-C equivalent (SIGINT to the whole group); sets SRV_STATUS.
stop_server()
{
    [ -n "$SRV_PID" ] || return 0
    kill -INT -- "-$SRV_PID" 2>/dev/null
    wait "$SRV_PID"
    SRV_STATUS=$?
    SRV_PID=
}

AGENT_PIDS=

# start_agent <machine_id> [extra agent flags...]: real agent in the background, logging to
# $TMP/agent-<machine_id>.log. Sets AGENT_PID.
start_agent()
{
    local mid=$1
    shift
    "$BIN/myrieye-agent" -H 127.0.0.1 -p "$PORT" --machine-id "$mid" "$@" \
        2>>"$TMP/agent-$mid.log" &
    AGENT_PID=$!
    AGENT_PIDS="$AGENT_PIDS $AGENT_PID"
}

stop_agents()
{
    for p in $AGENT_PIDS; do
        kill -TERM "$p" 2>/dev/null
        wait "$p" 2>/dev/null
    done
    AGENT_PIDS=
}

# ctl <args...>: runs myrieye-ctl against the test server.
ctl()
{
    "$BIN/myrieye-ctl" -s "$SOCK" "$@"
}

# two_agents: starts it-a then it-b so they get host ids 1 and 2.
two_agents()
{
    start_agent it-a
    wait_log "$TMP/server.log" 'HELLO machine_id=it-a' 3 || fail "it-a did not register"
    start_agent it-b
    wait_log "$TMP/server.log" 'HELLO machine_id=it-b' 3 || fail "it-b did not register"
    AGENT_B=$AGENT_PID
}

# task_state <id>: the state field of `ctl task <id>`.
task_state()
{
    ctl task "$1" | sed -n 's/^state: *//p'
}

# wait_state <id> <regex> <seconds>
wait_state()
{
    local i
    for i in $(seq $(($3 * 10))); do
        task_state "$1" | grep -qE "$2" && return 0
        sleep 0.1
    done
    return 1
}

# wait_cmd <seconds> <regex> <command...>: 0 once the command's output matches.
wait_cmd()
{
    local secs=$1 re=$2 i
    shift 2
    for i in $(seq $((secs * 10))); do
        "$@" 2>/dev/null | grep -qE "$re" && return 0
        sleep 0.1
    done
    return 1
}

# wait_log <file> <regex> <seconds>: 0 once the file has a matching line.
wait_log()
{
    local i
    for i in $(seq $(($3 * 10))); do
        grep -qE "$2" "$1" 2>/dev/null && return 0
        sleep 0.1
    done
    return 1
}

assert_no_ipc()
{
    [ ! -e "/dev/shm$SHM" ] || fail "shared memory /dev/shm$SHM left behind"
    [ ! -e "$SOCK" ] || fail "socket file $SOCK left behind"
}

cleanup()
{
    stop_agents
    if [ -n "$SRV_PID" ]; then
        kill -KILL -- "-$SRV_PID" 2>/dev/null
        wait "$SRV_PID" 2>/dev/null
    fi
    rm -f "/dev/shm$SHM"
    rm -rf "$TMP"
}
