#ifndef MYRIEYE_SERVER_WORKER_H
#define MYRIEYE_SERVER_WORKER_H

#include <stdint.h>
#include <sys/types.h>

#include "config.h"
#include "conn.h"
#include "registry.h"

#define WORKER_HELLO_TIMEOUT_MS 5000

struct worker;

/* One agent connection inside a worker. */
struct wconn {
    struct conn c;
    struct worker *w;
    int helloed;
    uint32_t host_id, gen;
    uint64_t accepted_ms, last_rx_ms;
    uint32_t events; /* currently registered epoll events */
    int dead;        /* closed; freed after the current epoll batch */
    struct wconn *prev, *next;
};

struct worker {
    int idx, ipc_fd, listen_fd, epfd, sigfd, timerfd;
    struct registry *reg;
    const struct srv_config *cfg;
    struct wconn *conns;
    struct wconn *graveyard; /* closed this batch; later events in it may still name them */
    uint32_t next_conn_id;
    int stopping;
};

/* Set by the master before forking; a worker exits if its parent is no longer this pid. */
extern pid_t worker_master_pid;

void worker_main(int idx, int ipc_fd, int listen_fd, struct registry *reg,
                 const struct srv_config *c) __attribute__((noreturn));

/* For handlers: queue a reply, or an ERROR frame. close=1 closes the connection after the
 * queued bytes are flushed (best effort). */
int wconn_reply(struct wconn *wc, uint16_t op, uint32_t req_id, const struct my_buf *body);
void wconn_error(struct wconn *wc, uint32_t req_id, uint16_t code, const char *msg, int close);
/* Worker → master notification with body u32 host_id, u32 gen. */
void worker_notify_host(struct worker *w, uint16_t op, uint32_t host_id, uint32_t gen);

#endif
