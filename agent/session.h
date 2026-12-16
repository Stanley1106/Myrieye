#ifndef MYRIEYE_AGENT_SESSION_H
#define MYRIEYE_AGENT_SESSION_H

#include <pthread.h>
#include <stdint.h>

#include "config.h"
#include "myrieye/buf.h"
#include "myrieye/msg.h"

/* One authenticated connection to the server. Sends are serialized by wlock. */
struct session {
    int fd;
    pthread_mutex_t wlock, tls_lock;
    SSL *tls;
    int read_ms, write_ms;
    uint32_t host_id, hb_interval_ms;
    struct my_buf rx;
};

/* Connects, sends HELLO and waits for HELLO_ACK within io_timeout_ms. On an ERROR reply
 * returns -1 with errno EACCES (AUTH), ENOSPC (FULL) or ECONNREFUSED. Afterwards the receive
 * timeout is 3 heartbeat intervals, so a silent server is detected. */
int session_open(struct session *s, const struct agent_config *c, const struct my_hello *h,
                 int io_timeout_ms);
int session_send(struct session *s, uint16_t op, uint32_t req_id, const struct my_buf *body);
/* 1 = frame, -1 = TLS close, error or timeout. */
int session_recv(struct session *s, struct my_hdr *h, const uint8_t **body);
int session_pending(struct session *s);
void session_close(struct session *s);

#endif
