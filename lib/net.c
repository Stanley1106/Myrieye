#include "myrieye/net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

int my_set_nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0)
        return -1;
    return 0;
}

static int clear_nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL);
    if (fl < 0 || fcntl(fd, F_SETFL, fl & ~O_NONBLOCK) < 0)
        return -1;
    return 0;
}

static void close_keep_errno(int fd)
{
    int e = errno;
    close(fd);
    errno = e;
}

int my_tcp_listen(const char *host, uint16_t port, int backlog)
{
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    if (host && *host) {
        if (inet_pton(AF_INET, host, &a.sin_addr) != 1) {
            errno = EINVAL;
            return -1;
        }
    } else {
        a.sin_addr.s_addr = htonl(INADDR_ANY);
    }
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    int one = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one) < 0 ||
        bind(fd, (struct sockaddr *)&a, sizeof a) < 0 || listen(fd, backlog) < 0) {
        close_keep_errno(fd);
        return -1;
    }
    return fd;
}

static int connect_one(const struct addrinfo *ai, int timeout_ms)
{
    int fd = socket(ai->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    if (connect(fd, ai->ai_addr, ai->ai_addrlen) < 0) {
        if (errno != EINPROGRESS) {
            close_keep_errno(fd);
            return -1;
        }
        struct pollfd p = {.fd = fd, .events = POLLOUT};
        int rc;
        do
            rc = poll(&p, 1, timeout_ms);
        while (rc < 0 && errno == EINTR);
        if (rc == 0) {
            close(fd);
            errno = ETIMEDOUT;
            return -1;
        }
        int err = 0;
        socklen_t len = sizeof err;
        if (rc < 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err) {
            if (err)
                errno = err;
            close_keep_errno(fd);
            return -1;
        }
    }
    int one = 1;
    if (clear_nonblock(fd) < 0 || setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one) < 0) {
        close_keep_errno(fd);
        return -1;
    }
    return fd;
}

int my_tcp_connect(const char *host, uint16_t port, int timeout_ms)
{
    struct addrinfo hints, *res, *ai;
    char svc[8];
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(svc, sizeof svc, "%u", (unsigned)port);
    if (getaddrinfo(host, svc, &hints, &res) != 0) {
        errno = EHOSTUNREACH;
        return -1;
    }
    int fd = -1;
    for (ai = res; ai && fd < 0; ai = ai->ai_next)
        fd = connect_one(ai, timeout_ms);
    int e = errno;
    freeaddrinfo(res);
    errno = e;
    return fd;
}

static int unix_addr(const char *path, struct sockaddr_un *a)
{
    memset(a, 0, sizeof *a);
    a->sun_family = AF_UNIX;
    if (strlen(path) >= sizeof a->sun_path) {
        errno = ENAMETOOLONG;
        return -1;
    }
    strcpy(a->sun_path, path);
    return 0;
}

int my_unix_listen(const char *path, mode_t mode, int backlog)
{
    struct sockaddr_un a;
    if (unix_addr(path, &a) < 0)
        return -1;
    if (unlink(path) < 0 && errno != ENOENT)
        return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0 || chmod(path, mode) < 0 ||
        listen(fd, backlog) < 0) {
        close_keep_errno(fd);
        return -1;
    }
    return fd;
}

int my_unix_connect(const char *path)
{
    struct sockaddr_un a;
    if (unix_addr(path, &a) < 0)
        return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    if (connect(fd, (struct sockaddr *)&a, sizeof a) < 0) {
        close_keep_errno(fd);
        return -1;
    }
    return fd;
}

int my_set_timeouts(int fd, int rcv_ms, int snd_ms)
{
    struct timeval r = {rcv_ms / 1000, (rcv_ms % 1000) * 1000};
    struct timeval s = {snd_ms / 1000, (snd_ms % 1000) * 1000};
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &r, sizeof r) < 0 ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &s, sizeof s) < 0)
        return -1;
    return 0;
}

int my_peer_ip(int fd, char out[46])
{
    struct sockaddr_storage ss;
    socklen_t len = sizeof ss;
    if (getpeername(fd, (struct sockaddr *)&ss, &len) < 0)
        return -1;
    const void *src;
    if (ss.ss_family == AF_INET)
        src = &((struct sockaddr_in *)&ss)->sin_addr;
    else if (ss.ss_family == AF_INET6)
        src = &((struct sockaddr_in6 *)&ss)->sin6_addr;
    else {
        strcpy(out, "local");
        return 0;
    }
    return inet_ntop(ss.ss_family, src, out, 46) ? 0 : -1;
}

ssize_t my_read_full(int fd, void *p, size_t n)
{
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, (char *)p + got, n - got);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (r == 0) {
            if (got == 0)
                return 0;
            errno = EPIPE;
            return -1;
        }
        got += (size_t)r;
    }
    return (ssize_t)n;
}

int my_write_full(int fd, const void *p, size_t n)
{
    size_t done = 0;
    int is_sock = 1; /* fall back to write() for pipes and files */
    while (done < n) {
        ssize_t w = is_sock ? send(fd, (const char *)p + done, n - done, MSG_NOSIGNAL)
                            : write(fd, (const char *)p + done, n - done);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            if (errno == ENOTSOCK && is_sock) {
                is_sock = 0;
                continue;
            }
            return -1;
        }
        done += (size_t)w;
    }
    return 0;
}

int my_send_frame(int fd, uint16_t op, uint32_t req_id, const struct my_buf *body)
{
    if (body && body->len > MY_MAX_BODY) {
        errno = EMSGSIZE;
        return -1;
    }
    struct my_buf f;
    my_buf_init(&f, MY_HDR_LEN + MY_MAX_BODY);
    const void *bp = body ? my_buf_ptr(body) : NULL;
    uint32_t blen = body ? (uint32_t)body->len : 0;
    int rc = my_frame_encode(&f, op, 0, req_id, bp, blen);
    if (rc == 0)
        rc = my_write_full(fd, my_buf_ptr(&f), f.len);
    int e = errno;
    my_buf_free(&f);
    errno = e;
    return rc;
}

int my_recv_frame(int fd, struct my_buf *scratch, struct my_hdr *hdr, const uint8_t **body)
{
    size_t flen;
    my_buf_clear(scratch);
    uint8_t *p = my_buf_reserve(scratch, MY_HDR_LEN);
    if (!p)
        return -1;
    ssize_t r = my_read_full(fd, p, MY_HDR_LEN);
    if (r <= 0)
        return (int)r;
    my_buf_commit(scratch, MY_HDR_LEN);
    int rc = my_frame_parse(my_buf_ptr(scratch), scratch->len, hdr, body, &flen);
    if (rc == MY_PARSE_NEED_MORE) {
        /* Header is valid (parse checked it); bytes 12..15 hold body_len. */
        const uint8_t *h = my_buf_ptr(scratch);
        size_t need = ((size_t)h[12] << 24) | ((size_t)h[13] << 16) | ((size_t)h[14] << 8) | h[15];
        p = my_buf_reserve(scratch, need);
        if (!p)
            return -1;
        r = my_read_full(fd, p, need);
        if (r != (ssize_t)need) {
            if (r == 0)
                errno = EPIPE;
            return -1;
        }
        my_buf_commit(scratch, need);
        rc = my_frame_parse(my_buf_ptr(scratch), scratch->len, hdr, body, &flen);
    }
    if (rc == MY_PARSE_OK)
        return 1;
    return rc - 100;
}
