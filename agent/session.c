#include "session.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

#include "myrieye/log.h"
#include "myrieye/net.h"

int session_open(struct session *s, const struct agent_config *c, const struct my_hello *h,
                 int io_timeout_ms)
{
    memset(s, 0, sizeof *s);
    s->fd = -1;
    pthread_mutex_init(&s->wlock, NULL);
    my_buf_init(&s->rx, MY_HDR_LEN + MY_MAX_BODY);

    struct my_buf body;
    struct my_hdr hdr;
    const uint8_t *rb;
    int err = ECONNREFUSED;
    my_buf_init(&body, 512);
    s->fd = my_tcp_connect(c->host, c->port, io_timeout_ms);
    if (s->fd < 0) {
        err = errno;
        goto fail;
    }
    if (my_set_timeouts(s->fd, io_timeout_ms, io_timeout_ms) < 0 || my_enc_hello(&body, h) < 0 ||
        my_send_frame(s->fd, MY_OP_HELLO, 1, &body) < 0) {
        err = errno;
        goto fail;
    }
    int rc = my_recv_frame(s->fd, &s->rx, &hdr, &rb);
    if (rc <= 0) {
        err = rc == 0 ? ECONNRESET : errno;
        goto fail;
    }
    if (hdr.opcode == MY_OP_ERROR) {
        struct my_error e;
        if (my_dec_error(rb, hdr.body_len, &e) == 0) {
            MY_ERROR("server rejected hello: %s (%s)", my_err_name(e.code), e.msg);
            err = e.code == MY_ERR_AUTH ? EACCES : e.code == MY_ERR_FULL ? ENOSPC : ECONNREFUSED;
        }
        goto fail;
    }
    struct my_hello_ack ack;
    if (hdr.opcode != MY_OP_HELLO_ACK || my_dec_hello_ack(rb, hdr.body_len, &ack) < 0 ||
        ack.hb_interval_ms == 0) {
        err = EPROTO;
        goto fail;
    }
    s->host_id = ack.host_id;
    s->hb_interval_ms = ack.hb_interval_ms;
    if (my_set_timeouts(s->fd, (int)(3 * ack.hb_interval_ms), io_timeout_ms) < 0) {
        err = errno;
        goto fail;
    }
    my_buf_free(&body);
    return 0;
fail:
    my_buf_free(&body);
    session_close(s);
    errno = err;
    return -1;
}

int session_send(struct session *s, uint16_t op, uint32_t req_id, const struct my_buf *body)
{
    pthread_mutex_lock(&s->wlock);
    int rc = my_send_frame(s->fd, op, req_id, body);
    pthread_mutex_unlock(&s->wlock);
    return rc;
}

int session_recv(struct session *s, struct my_hdr *h, const uint8_t **body)
{
    return my_recv_frame(s->fd, &s->rx, h, body);
}

void session_close(struct session *s)
{
    if (s->fd >= 0)
        close(s->fd);
    s->fd = -1;
    my_buf_free(&s->rx);
    pthread_mutex_destroy(&s->wlock);
}
