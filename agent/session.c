#include "session.h"

#include <errno.h>
#include <openssl/err.h>
#include "myrieye/clock.h"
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
    pthread_mutex_init(&s->tls_lock, NULL);
    s->read_ms = s->write_ms = io_timeout_ms;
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
    const char *key = my_keys_get(c->keys, h->machine_id);
    if (!key) {
        err = EACCES;
        goto fail;
    }
    s->tls = my_tls_connect(c->tls, s->fd, c->host, io_timeout_ms);
    if (!s->tls) {
        err = errno;
        goto fail;
    }
    struct my_hello hello = *h;
    strcpy(hello.token, key);
    int encoded = my_enc_hello(&body, &hello);
    OPENSSL_cleanse(hello.token, sizeof hello.token);
    int sent = encoded == 0 ? session_send(s, MY_OP_HELLO, 1, &body) : -1;
    if (body.len)
        OPENSSL_cleanse(my_buf_ptr(&body), body.len);
    if (sent < 0) {
        err = errno;
        goto fail;
    }
    int rc = session_recv(s, &hdr, &rb);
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
    s->read_ms = (int)(3 * ack.hb_interval_ms);
    my_buf_free(&body);
    return 0;
fail:
    my_buf_free(&body);
    session_close(s);
    errno = err;
    return -1;
}

/* SSL objects are not thread-safe. Serialize each SSL call, never hold the lock
 * while waiting for the socket: the heartbeat and receiver can make progress. */
static int transfer(struct session *s, uint8_t *p, size_t n, int write)
{
    size_t done = 0;
    uint64_t deadline = my_now_ms() + (uint64_t)(write ? s->write_ms : s->read_ms);
    while (done < n) {
        pthread_mutex_lock(&s->tls_lock);
        ERR_clear_error();
        int rc = write ? SSL_write(s->tls, p + done, (int)(n - done))
                       : SSL_read(s->tls, p + done, (int)(n - done));
        int retry = rc <= 0 ? my_tls_retry(s->tls, rc) : 0;
        pthread_mutex_unlock(&s->tls_lock);
        if (rc > 0)
            done += (size_t)rc;
        else if (retry < 0 || my_tls_wait(s->fd, retry, deadline) < 0)
            return -1;
    }
    return 0;
}

int session_send(struct session *s, uint16_t op, uint32_t req_id, const struct my_buf *body)
{
    struct my_buf f;
    my_buf_init(&f, MY_HDR_LEN + MY_MAX_BODY);
    int rc = my_frame_encode(&f, op, 0, req_id, body ? my_buf_ptr(body) : NULL,
                             body ? (uint32_t)body->len : 0);
    if (rc == 0) {
        pthread_mutex_lock(&s->wlock);
        rc = transfer(s, my_buf_ptr(&f), f.len, 1);
        pthread_mutex_unlock(&s->wlock);
    }
    if (op == MY_OP_HELLO && f.len)
        OPENSSL_cleanse(my_buf_ptr(&f), f.len);
    my_buf_free(&f);
    return rc;
}

int session_recv(struct session *s, struct my_hdr *h, const uint8_t **body)
{
    size_t flen;
    my_buf_clear(&s->rx);
    uint8_t *p = my_buf_reserve(&s->rx, MY_HDR_LEN);
    if (!p || transfer(s, p, MY_HDR_LEN, 0) < 0)
        return -1;
    my_buf_commit(&s->rx, MY_HDR_LEN);
    int rc = my_frame_parse(my_buf_ptr(&s->rx), s->rx.len, h, body, &flen);
    if (rc == MY_PARSE_NEED_MORE) {
        const uint8_t *head = my_buf_ptr(&s->rx);
        size_t need = ((size_t)head[12] << 24) | ((size_t)head[13] << 16) |
                      ((size_t)head[14] << 8) | head[15];
        p = my_buf_reserve(&s->rx, need);
        if (!p || transfer(s, p, need, 0) < 0)
            return -1;
        my_buf_commit(&s->rx, need);
        rc = my_frame_parse(my_buf_ptr(&s->rx), s->rx.len, h, body, &flen);
    }
    if (rc == MY_PARSE_OK)
        return 1;
    errno = EPROTO;
    return -1;
}

int session_pending(struct session *s)
{
    pthread_mutex_lock(&s->tls_lock);
    int n = SSL_pending(s->tls);
    pthread_mutex_unlock(&s->tls_lock);
    return n;
}

void session_close(struct session *s)
{
    SSL_free(s->tls);
    if (s->fd >= 0)
        close(s->fd);
    s->fd = -1;
    my_buf_free(&s->rx);
    pthread_mutex_destroy(&s->tls_lock);
    pthread_mutex_destroy(&s->wlock);
}
