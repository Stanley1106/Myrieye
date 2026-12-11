# Helpers for tests/integration.sh. Sourced, not executed.
BUILD=${BUILD:-build}
BIN=$BUILD/bin
MKFRAME=$BUILD/tests/mkframe
TOKEN=it-token
PORT=$((20000 + $$ % 20000))
SHM=/myrieye-it-$$
TMP=$(mktemp -d /tmp/myrieye-it.XXXXXX)
SOCK=$TMP/ctl.sock
AUDIT=$TMP/audit.log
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
    setsid "$BIN/myrieyed" -p "$PORT" -n "$SHM" -s "$SOCK" -a "$AUDIT" -t "$TOKEN" "$@" \
        2>>"$TMP/server.log" &
    SRV_PID=$!
    for _ in $(seq 50); do
        [ -S "$SOCK" ] && return 0
        sleep 0.1
    done
    fail "server did not create $SOCK"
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

assert_no_ipc()
{
    [ ! -e "/dev/shm$SHM" ] || fail "shared memory /dev/shm$SHM left behind"
    [ ! -e "$SOCK" ] || fail "socket file $SOCK left behind"
}

cleanup()
{
    if [ -n "$SRV_PID" ]; then
        kill -KILL -- "-$SRV_PID" 2>/dev/null
        wait "$SRV_PID" 2>/dev/null
    fi
    rm -f "/dev/shm$SHM"
    rm -rf "$TMP"
}
