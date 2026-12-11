#ifndef MYRIEYE_SERVER_IPC_H
#define MYRIEYE_SERVER_IPC_H

#include <stdint.h>

#include "myrieye/buf.h"
#include "myrieye/proto.h"

/* Master <-> worker channel: one frame per SOCK_SEQPACKET message. */
int ipc_pair(int sv[2]); /* CLOEXEC, SO_SNDTIMEO 1000 ms on both ends */
int ipc_send(int fd, uint16_t op, uint32_t req_id, const struct my_buf *body);
/* 1 = frame (*body points into scratch), 0 = EOF, -1 = error or invalid message. */
int ipc_recv(int fd, struct my_buf *scratch, struct my_hdr *hdr, const uint8_t **body);

/* Master side: frames for one worker, sent without blocking so the master keeps reading the
 * worker's results while it dispatches (both sides blocking on full buffers would stall). */
struct ipc_out {
    int fd; /* -1 while the worker is not running */
    struct my_buf q;
};
void ipc_out_init(struct ipc_out *o, int fd);
void ipc_out_reset(struct ipc_out *o); /* drops queued frames, fd = -1 */
/* -1 if the worker is not running, the frame is invalid, or the queue is full. */
int ipc_queue(struct ipc_out *o, uint16_t op, uint32_t req_id, const struct my_buf *body);
/* 1 = queue empty, 0 = socket full (wait for EPOLLOUT), -1 = error. */
int ipc_out_flush(struct ipc_out *o);

#endif
