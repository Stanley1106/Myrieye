#include "ipc.h"

#include <errno.h>
#include <sys/socket.h>
#include <unistd.h>

#include "myrieye/net.h"

#define IPC_SEND_TIMEOUT_MS 1000
#define IPC_MSG_MAX (MY_HDR_LEN + MY_MAX_BODY)
#define IPC_OUTQ_MAX (64u << 20)

int ipc_pair(int sv[2])
{
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) < 0)
        return -1;
    int big = IPC_MSG_MAX * 2;
    for (int i = 0; i < 2; i++) {
        /* best effort: room for at least one maximum-size message */
        setsockopt(sv[i], SOL_SOCKET, SO_SNDBUF, &big, sizeof big);
        if (my_set_timeouts(sv[i], 0, IPC_SEND_TIMEOUT_MS) < 0) {
            int e = errno;
            close(sv[0]);
            close(sv[1]);
            errno = e;
            return -1;
        }
    }
    return 0;
}

int ipc_send(int fd, uint16_t op, uint32_t req_id, const struct my_buf *body)
{
    struct my_buf f;
    my_buf_init(&f, IPC_MSG_MAX);
    int rc = my_frame_encode(&f, op, 0, req_id, body ? my_buf_ptr(body) : NULL,
                             body ? (uint32_t)body->len : 0);
    while (rc == 0) {
        ssize_t n = send(fd, my_buf_ptr(&f), f.len, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR)
            continue;
        if (n != (ssize_t)f.len)
            rc = -1;
        break;
    }
    int e = errno;
    my_buf_free(&f);
    errno = e;
    return rc;
}

void ipc_out_init(struct ipc_out *o, int fd)
{
    o->fd = fd;
    my_buf_init(&o->q, IPC_OUTQ_MAX);
}

void ipc_out_reset(struct ipc_out *o)
{
    my_buf_free(&o->q);
    ipc_out_init(o, -1);
}

int ipc_queue(struct ipc_out *o, uint16_t op, uint32_t req_id, const struct my_buf *body)
{
    if (o->fd < 0) {
        errno = ENOTCONN;
        return -1;
    }
    return my_frame_encode(&o->q, op, 0, req_id, body ? my_buf_ptr(body) : NULL,
                           body ? (uint32_t)body->len : 0);
}

int ipc_out_flush(struct ipc_out *o)
{
    while (o->q.len) {
        const uint8_t *p = my_buf_ptr(&o->q);
        size_t n = MY_HDR_LEN + ((size_t)p[12] << 24 | (size_t)p[13] << 16 | (size_t)p[14] << 8 |
                                 p[15]); /* body_len, big-endian */
        ssize_t w = send(o->fd, p, n, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR)
            continue;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return 0;
        if (w != (ssize_t)n)
            return -1;
        my_buf_consume(&o->q, n);
    }
    return 1;
}

int ipc_recv(int fd, struct my_buf *scratch, struct my_hdr *hdr, const uint8_t **body)
{
    my_buf_clear(scratch);
    uint8_t *p = my_buf_reserve(scratch, IPC_MSG_MAX);
    if (!p)
        return -1;
    ssize_t n;
    do
        n = recv(fd, p, IPC_MSG_MAX, MSG_TRUNC);
    while (n < 0 && errno == EINTR);
    if (n <= 0)
        return (int)n;
    if ((size_t)n > IPC_MSG_MAX) {
        errno = EMSGSIZE;
        return -1;
    }
    my_buf_commit(scratch, (size_t)n);
    size_t flen;
    if (my_frame_parse(p, (size_t)n, hdr, body, &flen) != MY_PARSE_OK || flen != (size_t)n) {
        errno = EPROTO;
        return -1;
    }
    return 1;
}
