#include "conn.h"

#include <errno.h>
#include <sys/socket.h>
#include <unistd.h>

#include <poll.h>
#include <openssl/err.h>

#define READ_CHUNK 65536u

void conn_init(struct conn *c, int fd, uint32_t id)
{
    c->fd = fd;
    c->id = id;
    c->user = NULL;
    c->closing = 0;
    c->tls = NULL;
    c->tls_ready = c->handshake_wait = c->read_wait = c->write_wait = 0;
    c->write_retry = 0;
    my_buf_init(&c->rx, CONN_RX_MAX);
    my_buf_init(&c->tx, CONN_TX_MAX);
}

void conn_free(struct conn *c)
{
    SSL_free(c->tls);
    c->tls = NULL;
    if (c->fd >= 0)
        close(c->fd);
    c->fd = -1;
    my_buf_free(&c->rx);
    my_buf_free(&c->tx);
}

/* Dispatches every complete frame in rx. 0 = keep going, -1 = close (*why set). */
static int drain_frames(struct conn *c, conn_frame_fn on_frame, void *ctx, int *why)
{
    while (!c->closing) {
        struct my_hdr h;
        const uint8_t *body;
        size_t flen;
        int rc = my_frame_parse(my_buf_ptr(&c->rx), c->rx.len, &h, &body, &flen);
        if (rc == MY_PARSE_NEED_MORE)
            return 0;
        if (rc < 0) {
            *why = rc;
            return -1;
        }
        if (on_frame(c, &h, body, ctx) < 0) {
            *why = CONN_CLOSED_BY_HANDLER;
            return -1;
        }
        my_buf_consume(&c->rx, flen);
    }
    *why = CONN_CLOSED_BY_HANDLER;
    return -1;
}

int conn_on_readable(struct conn *c, conn_frame_fn on_frame, void *ctx, int *why)
{
    while (conn_wants_read(c)) {
        size_t room = c->rx.max - c->rx.len;
        size_t want = room < READ_CHUNK ? room : READ_CHUNK;
        uint8_t *p = my_buf_reserve(&c->rx, want);
        if (!p || want == 0) { /* cannot happen: parse rejects frames larger than rx */
            *why = MY_PARSE_TOO_LARGE;
            return -1;
        }
        ssize_t n;
        if (c->tls) {
            ERR_clear_error();
            n = SSL_read(c->tls, p, (int)want);
            c->read_wait = 0;
            if (n <= 0) {
                int ev = my_tls_retry(c->tls, (int)n);
                if (ev > 0) {
                    c->read_wait = ev;
                    return 0;
                }
                *why = -1;
                return -1;
            }
        } else
            n = read(c->fd, p, want);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return 0;
            *why = -1;
            return -1;
        }
        if (n == 0) {
            *why = 0;
            return -1;
        }
        my_buf_commit(&c->rx, (size_t)n);
        if (drain_frames(c, on_frame, ctx, why) < 0)
            return -1;
    }
    return 0;
}

int conn_queue(struct conn *c, uint16_t op, uint32_t req_id, const struct my_buf *body)
{
    return my_frame_encode(&c->tx, op, 0, req_id, body ? my_buf_ptr(body) : NULL,
                           body ? (uint32_t)body->len : 0);
}

int conn_flush(struct conn *c)
{
    while (c->tx.len) {
        ssize_t n;
        if (c->tls) {
            if (!c->tls_ready)
                return -1;
            size_t len = c->write_retry ? c->write_retry : c->tx.len;
            if (len > READ_CHUNK)
                len = READ_CHUNK;
            ERR_clear_error();
            n = SSL_write(c->tls, my_buf_ptr(&c->tx), (int)len);
            c->write_wait = 0;
            if (n <= 0) {
                int ev = my_tls_retry(c->tls, (int)n);
                if (ev > 0) {
                    c->write_wait = ev;
                    c->write_retry = len;
                    return 0;
                }
                return -1;
            }
            c->write_retry = 0;
        } else
            n = send(c->fd, my_buf_ptr(&c->tx), c->tx.len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return 0;
            return -1;
        }
        my_buf_consume(&c->tx, (size_t)n);
    }
    return 1;
}
