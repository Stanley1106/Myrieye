# TLS peers for protocol tests. The raw peer is used only for downgrade/timeout tests.
peer_open()
{
    coproc TLS_PEER { exec openssl s_client -connect "127.0.0.1:$PORT" -tls1_3 \
        -verify_ip 127.0.0.1 -verify_return_error -CAfile "$MYRIEYE_CA" -quiet 2>/dev/null; }
    PEER_PID=$TLS_PEER_PID
    exec 3>&"${TLS_PEER[1]}" 4<&"${TLS_PEER[0]}"
}
raw_peer_open()
{
    PEER_PID=
    exec 3<>"/dev/tcp/127.0.0.1/$PORT" 4<&3
}
peer_close()
{
    exec 3>&- 4<&-
    if [ -n "${PEER_PID:-}" ]; then
        kill "$PEER_PID" 2>/dev/null || :
        wait "$PEER_PID" 2>/dev/null || :
    fi
}
peer_send()
{
    "$MKFRAME" "$1" "$2" "${3:-$TOKEN}" "${4:-it-peer}" >&3
}
peer_read()
{
    local f=$TMP/peer.bin rc
    timeout "$1" cat <&4 >"$f"
    rc=$?
    PEER_EOF=0
    [ "$rc" = 124 ] || PEER_EOF=1
    PEER_OUT=$(od -An -v -tx1 "$f" | tr -s ' \n' ' ')
}
