# Raw-bash peers over /dev/tcp. Sourced by tests/integration.sh.

# peer_open: opens fd 3 to the server.
peer_open()
{
    exec 3<>"/dev/tcp/127.0.0.1/$PORT"
}

peer_close()
{
    exec 3<&- 3>&-
}

# peer_send <op> <req_id> [token] [machine_id]: writes one frame from mkframe.
peer_send()
{
    "$MKFRAME" "$1" "$2" "${3:-$TOKEN}" "${4:-it-peer}" >&3
}

# peer_read <seconds>: reads until EOF or timeout. Sets PEER_OUT (hex bytes on one line) and
# PEER_EOF (1 when the server closed the connection).
peer_read()
{
    local f=$TMP/peer.bin rc
    timeout "$1" cat <&3 >"$f"
    rc=$?
    # timeout exits 124 when cat was still waiting, i.e. no EOF
    PEER_EOF=0
    [ "$rc" = 124 ] || PEER_EOF=1
    PEER_OUT=$(od -An -v -tx1 "$f" | tr -s ' \n' ' ')
}
