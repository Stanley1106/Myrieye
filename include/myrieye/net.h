#ifndef MYRIEYE_NET_H
#define MYRIEYE_NET_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "myrieye/buf.h"
#include "myrieye/proto.h"

/* IPv4. host NULL or "" binds all interfaces. SO_REUSEADDR, O_NONBLOCK, CLOEXEC. */
int my_tcp_listen(const char *host, uint16_t port, int backlog);
/* Resolves host, connects within timeout_ms; returns a blocking fd with TCP_NODELAY, CLOEXEC. */
int my_tcp_connect(const char *host, uint16_t port, int timeout_ms);
/* Replaces a stale file at path, chmods it to mode; O_NONBLOCK, CLOEXEC. */
int my_unix_listen(const char *path, mode_t mode, int backlog);
int my_unix_connect(const char *path); /* blocking, CLOEXEC */
int my_set_nonblock(int fd);
int my_set_timeouts(int fd, int rcv_ms, int snd_ms);
int my_peer_ip(int fd, char out[46]);

/* Returns n, 0 on clean EOF before the first byte, -1 on error or EOF mid-read (EPIPE). */
ssize_t my_read_full(int fd, void *p, size_t n);
int my_write_full(int fd, const void *p, size_t n); /* MSG_NOSIGNAL on sockets; EINTR-safe */

/* Blocking frame I/O for local ctl and test helpers. Network agents use TLS sessions. body may be
 * NULL. */
int my_send_frame(int fd, uint16_t op, uint32_t req_id, const struct my_buf *body);
/* 1 = frame (hdr, *body valid until the next call; points into scratch), 0 = EOF, -1 = io
 * error, or (my_parse_rc - 100) on a protocol error. scratch's max must fit the frame. */
int my_recv_frame(int fd, struct my_buf *scratch, struct my_hdr *hdr, const uint8_t **body);

#endif
