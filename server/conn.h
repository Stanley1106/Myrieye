#ifndef MYRIEYE_SERVER_CONN_H
#define MYRIEYE_SERVER_CONN_H

#include <stdint.h>
#include "myrieye/security.h"

#include "myrieye/buf.h"
#include "myrieye/proto.h"

#define CONN_RX_MAX (MY_MAX_BODY + MY_HDR_LEN)
#define CONN_TX_HIGH (4u << 20) /* stop reading while more than this is queued */
#define CONN_TX_MAX (16u << 20)
#define CONN_CLOSED_BY_HANDLER 2 /* *why value when on_frame returned -1 */

/* A non-blocking stream socket with framed input and buffered output. */
struct conn {
    int fd;
    struct my_buf rx, tx;
    uint32_t id;
    void *user;
    int closing;
    SSL *tls;
    int tls_ready, handshake_wait, read_wait, write_wait;
    size_t write_retry;
};

typedef int (*conn_frame_fn)(struct conn *c, const struct my_hdr *h, const uint8_t *body,
                             void *ctx);

void conn_init(struct conn *c, int fd, uint32_t id);
void conn_free(struct conn *c); /* closes fd */
/* Reads until EAGAIN and calls on_frame for each complete frame (body points into rx; valid
 * only during the call). Returns 0, or -1 when the connection must be closed: *why is 0 for
 * EOF, -1 with errno for an I/O error, a negative my_parse_rc for a bad frame, or
 * CONN_CLOSED_BY_HANDLER. Stops early when on_frame returns -1 or sets c->closing, and
 * stops reading (returns 0) while conn_wants_read() is false. */
int conn_on_readable(struct conn *c, conn_frame_fn on_frame, void *ctx, int *why);
int conn_queue(struct conn *c, uint16_t op, uint32_t req_id, const struct my_buf *body);
int conn_flush(struct conn *c); /* 1 = all sent, 0 = EAGAIN (want EPOLLOUT), -1 = error */

static inline int conn_wants_read(const struct conn *c)
{
    return c->tx.len < CONN_TX_HIGH;
}

#endif
