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

#endif
