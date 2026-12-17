#include "worker.h"

#include <errno.h>
#include <poll.h>
#include <openssl/err.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include "agent_handlers.h"
#include "ipc.h"
#include "myrieye/clock.h"
#include "myrieye/log.h"
#include "myrieye/msg.h"

#define MAX_EVENTS 64

pid_t worker_master_pid;

/* epoll data for the worker's own fds; connections use their struct wconn pointer. */
static int tag_listen, tag_ipc, tag_sig, tag_timer;

static char log_tag[32];

/* ---- connection helpers ------------------------------------------------ */

int wconn_reply(struct wconn *wc, uint16_t op, uint32_t req_id, const struct my_buf *body)
{
    if (conn_queue(&wc->c, op, req_id, body) < 0) {
        MY_WARN("conn %u: output buffer full, closing", wc->c.id);
        wc->c.closing = 1;
        return -1;
    }
    return 0;
}

void wconn_error(struct wconn *wc, uint32_t req_id, uint16_t code, const char *msg, int close)
{
    struct my_error e = {.code = code};
    struct my_buf b;
    snprintf(e.msg, sizeof e.msg, "%s", msg);
    my_buf_init(&b, 256);
    if (my_enc_error(&b, &e) == 0)
        wconn_reply(wc, MY_OP_ERROR, req_id, &b);
    my_buf_free(&b);
    if (close)
        wc->c.closing = 1;
}

void worker_notify_host(struct worker *w, uint16_t op, uint32_t host_id, uint32_t gen)
{
    struct my_buf b;
    struct my_wr wr;
    my_buf_init(&b, 8);
    wr = (struct my_wr){&b, 0};
    my_wr_u32(&wr, host_id);
    my_wr_u32(&wr, gen);
    if (ipc_send(w->ipc_fd, op, 0, &b) < 0)
        MY_WARN("cannot notify master about host %u: %s", host_id, strerror(errno));
    my_buf_free(&b);
}

static void set_events(struct worker *w, struct wconn *wc)
{
    struct conn *c = &wc->c;
    uint32_t ev = EPOLLIN;
    if (!c->tls_ready)
        ev = c->handshake_wait == POLLOUT ? EPOLLOUT : EPOLLIN;
    else if (c->write_wait)
        ev = c->write_wait == POLLOUT ? EPOLLOUT : EPOLLIN;
    else if (c->read_wait == POLLOUT)
        ev = EPOLLOUT;
    else
        ev = (conn_wants_read(c) ? EPOLLIN : 0) | (c->tx.len ? EPOLLOUT : 0);
    if (ev == wc->events)
        return;
    struct epoll_event e = {.events = ev, .data.ptr = wc};
    epoll_ctl(w->epfd, EPOLL_CTL_MOD, wc->c.fd, &e);
    wc->events = ev;
}

/* Closes a connection. A helloed host goes offline only if this connection still owns it. */
static void close_conn(struct worker *w, struct wconn *wc)
{
    if (wc->dead)
        return;
    if (wc->c.tx.len)
        conn_flush(&wc->c); /* best effort: deliver a final ERROR frame */
    if (wc->helloed && reg_host_down(w->reg, wc->host_id, wc->gen) == 0) {
        MY_INFO("offline host_id=%u gen=%u", wc->host_id, wc->gen);
        worker_notify_host(w, MY_OP_ROUTE_HOST_DOWN, wc->host_id, wc->gen);
    }
    epoll_ctl(w->epfd, EPOLL_CTL_DEL, wc->c.fd, NULL);
    if (wc->prev)
        wc->prev->next = wc->next;
    else
        w->conns = wc->next;
    if (wc->next)
        wc->next->prev = wc->prev;
    MY_DEBUG("conn %u closed", wc->c.id);
    conn_free(&wc->c);
    atomic_fetch_sub(&w->reg->sh->active_conns, 1);
    wc->dead = 1;
    wc->next = w->graveyard;
    w->graveyard = wc;
}

static void free_graveyard(struct worker *w)
{
    while (w->graveyard) {
        struct wconn *wc = w->graveyard;
        w->graveyard = wc->next;
        free(wc);
    }
}

/* ---- frame dispatch ---------------------------------------------------- */

static int on_frame(struct conn *c, const struct my_hdr *h, const uint8_t *body, void *ctx)
{
    struct wconn *wc = ctx;
    (void)c;
    atomic_fetch_add(&wc->w->reg->sh->total_frames, 1);
    wc->last_rx_ms = my_now_ms();
    if (!wc->helloed && h->opcode != MY_OP_HELLO) {
        wconn_error(wc, h->req_id, MY_ERR_PROTOCOL, "hello required", 1);
        return 0;
    }
    const struct my_handler *hd = my_handler_find(agent_handlers, agent_handlers_len, h->opcode);
    if (!hd) {
        wconn_error(wc, h->req_id, MY_ERR_UNSUPPORTED, my_op_name(h->opcode), 0);
        return 0;
    }
    return hd->fn(wc, h, body);
}

static void on_conn_event(struct worker *w, struct wconn *wc, uint32_t ev)
{
    int why = 0;
    if (wc->dead) /* closed by an earlier event in this batch */
        return;
    struct conn *c = &wc->c;
    if (ev & (EPOLLHUP | EPOLLERR)) {
        close_conn(w, wc);
        return;
    }
    if (!c->tls_ready) {
        ERR_clear_error();
        int rc = SSL_accept(c->tls);
        if (rc != 1) {
            c->handshake_wait = my_tls_retry(c->tls, rc);
            if (c->handshake_wait < 0) {
                close_conn(w, wc);
                return;
            }
            set_events(w, wc);
            return;
        }
        c->tls_ready = 1;
    }
    if (c->write_wait) {
        if (conn_flush(c) < 0) {
            close_conn(w, wc);
            return;
        }
        if (c->write_wait) {
            set_events(w, wc);
            return;
        }
    }
    if ((ev & EPOLLIN) || c->read_wait == POLLOUT || SSL_pending(c->tls)) {
        if (conn_on_readable(c, on_frame, wc, &why) < 0) {
            if (why < 0 && why != -1)
                MY_INFO("conn %u: %s, closing", c->id, my_parse_strerror(why));
            close_conn(w, wc);
            return;
        }
    }
    if (c->tx.len && c->read_wait != POLLOUT && conn_flush(c) < 0) {
        close_conn(w, wc);
        return;
    }
    set_events(w, wc);
}

static void accept_all(struct worker *w)
{
    for (;;) {
        int fd = accept4(w->listen_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EINTR || errno == ECONNABORTED)
                continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK)
                MY_WARN("accept: %s", strerror(errno));
            return;
        }
        struct wconn *wc = calloc(1, sizeof *wc);
        if (!wc) {
            close(fd);
            continue;
        }
        conn_init(&wc->c, fd, ++w->next_conn_id);
        wc->c.tls = SSL_new(w->cfg->tls);
        if (!wc->c.tls || SSL_set_fd(wc->c.tls, fd) != 1) {
            conn_free(&wc->c);
            free(wc);
            continue;
        }
        SSL_set_accept_state(wc->c.tls);
        wc->w = w;
        wc->accepted_ms = wc->last_rx_ms = my_now_ms();
        wc->events = EPOLLIN;
        struct epoll_event e = {.events = EPOLLIN, .data.ptr = wc};
        if (epoll_ctl(w->epfd, EPOLL_CTL_ADD, fd, &e) < 0) {
            conn_free(&wc->c);
            free(wc);
            continue;
        }
        wc->next = w->conns;
        if (w->conns)
            w->conns->prev = wc;
        w->conns = wc;
        atomic_fetch_add(&w->reg->sh->active_conns, 1);
        MY_DEBUG("conn %u accepted", wc->c.id);
    }
}

/* ---- periodic sweep ---------------------------------------------------- */

static void sweep(struct worker *w)
{
    uint64_t now = my_now_ms(), idle_max = 3ull * w->cfg->hb_interval_ms;
    for (struct wconn *wc = w->conns, *n; wc; wc = n) {
        n = wc->next;
        if (!wc->helloed) {
            if (now - wc->accepted_ms > WORKER_HELLO_TIMEOUT_MS) {
                MY_INFO("conn %u: no hello within %d ms, closing", wc->c.id,
                        WORKER_HELLO_TIMEOUT_MS);
                close_conn(w, wc);
            }
        } else if (reg_gen(w->reg, wc->host_id) != wc->gen) {
            MY_INFO("conn %u: host %u replaced by a newer connection", wc->c.id, wc->host_id);
            close_conn(w, wc);
        } else if (now - wc->last_rx_ms > idle_max) {
            MY_INFO("host %u: no heartbeat for %llu ms, closing", wc->host_id,
                    (unsigned long long)(now - wc->last_rx_ms));
            close_conn(w, wc);
        }
    }
}

/* ---- master channel ---------------------------------------------------- */

static struct wconn *find_host(struct worker *w, uint32_t host_id, uint32_t gen)
{
    for (struct wconn *wc = w->conns; wc; wc = wc->next)
        if (wc->helloed && wc->host_id == host_id && wc->gen == gen && !wc->c.closing)
            return wc;
    return NULL;
}

/* ROUTE_EXEC: u32 host_id, u32 gen, then the EXEC body for the agent. */
static void route_exec(struct worker *w, const struct my_hdr *h, const uint8_t *body)
{
    struct my_rd r;
    struct my_exec ex;
    my_rd_init(&r, body, h->body_len);
    uint32_t host_id = my_rd_u32(&r), gen = my_rd_u32(&r);
    if (!my_rd_ok(&r) || my_dec_exec(body + 8, h->body_len - 8, &ex) < 0) {
        MY_WARN("malformed ROUTE_EXEC from master");
        return;
    }
    struct wconn *wc = find_host(w, host_id, gen);
    if (!wc) {
        /* the connection went away after the master chose us: let it fail the task */
        worker_notify_host(w, MY_OP_ROUTE_HOST_DOWN, host_id, gen);
        return;
    }
    struct my_buf b;
    my_buf_init(&b, MY_MAX_BODY);
    MY_DEBUG("task %u -> host %u", ex.task_id, host_id);
    int ok = my_enc_exec(&b, &ex) == 0 && wconn_reply(wc, MY_OP_EXEC, ex.task_id, &b) == 0 &&
             (wc->c.write_wait || wc->c.read_wait == POLLOUT || conn_flush(&wc->c) >= 0);
    my_buf_free(&b);
    if (ok)
        set_events(w, wc);
    else
        close_conn(w, wc);
}

static void route_upload(struct worker *w, const struct my_hdr *h, const uint8_t *body)
{
    struct my_rd r;
    my_rd_init(&r, body, h->body_len);
    uint32_t gen = my_rd_u32(&r);
    struct my_file_upload v;
    if (!my_rd_ok(&r) || my_dec_file_upload(body + 4, h->body_len - 4, &v) < 0)
        return;
    struct wconn *wc = find_host(w, v.host_id, gen);
    struct my_buf b;
    my_buf_init(&b, 37000);
    int rc = -1;
    if (wc && my_enc_file_upload(&b, &v) == 0)
        rc = wconn_reply(wc, MY_OP_FILE_UPLOAD, h->req_id, &b);
    if (rc == 0 && conn_flush(&wc->c) >= 0) {
        set_events(w, wc);
    } else {
        if (wc)
            close_conn(w, wc);
        my_buf_clear(&b);
        struct my_wr wr = {&b, 0};
        my_wr_u32(&wr, gen);
        struct my_file_result result = {v.host_id, v.transfer_id, MY_ERR_DISCONNECTED};
        if (!wr.err && my_enc_file_result(&b, &result) == 0)
            ipc_send(w->ipc_fd, MY_OP_ROUTE_UPLOAD_RESULT, h->req_id, &b);
    }
    my_buf_free(&b);
}

static void route_download(struct worker *w, const struct my_hdr *h, const uint8_t *body)
{
    struct my_rd r;
    my_rd_init(&r, body, h->body_len);
    uint32_t gen = my_rd_u32(&r);
    struct my_file_download v;
    if (!my_rd_ok(&r) || my_dec_file_download(body + 4, h->body_len - 4, &v) < 0)
        return;
    struct wconn *wc = find_host(w, v.host_id, gen);
    struct my_buf b;
    my_buf_init(&b, 37000);
    int rc = -1;
    if (wc && my_enc_file_download(&b, &v) == 0)
        rc = wconn_reply(wc, MY_OP_FILE_DOWNLOAD, h->req_id, &b);
    if (rc == 0 && conn_flush(&wc->c) >= 0)
        set_events(w, wc);
    else if (wc)
        close_conn(w, wc);
    my_buf_free(&b);
}

static void on_ipc(struct worker *w)
{
    struct my_buf scratch;
    struct my_hdr h;
    const uint8_t *body;
    my_buf_init(&scratch, MY_HDR_LEN + MY_MAX_BODY);
    int rc = ipc_recv(w->ipc_fd, &scratch, &h, &body);
    if (rc <= 0) {
        if (rc < 0 && errno == EAGAIN) {
            my_buf_free(&scratch);
            return;
        }
        MY_WARN("master channel closed; exiting");
        w->stopping = 1;
    } else if (h.opcode == MY_OP_SHUTDOWN) {
        MY_DEBUG("shutdown requested by master");
        w->stopping = 1;
    } else if (h.opcode == MY_OP_ROUTE_UPLOAD) {
        route_upload(w, &h, body);
    } else if (h.opcode == MY_OP_ROUTE_DOWNLOAD) {
        route_download(w, &h, body);
    } else if (h.opcode == MY_OP_ROUTE_EXEC) {
        route_exec(w, &h, body);
    } else {
        MY_WARN("unexpected %s from master", my_op_name(h.opcode));
    }
    my_buf_free(&scratch);
}

/* ---- setup and loop ---------------------------------------------------- */

static int add_fd(struct worker *w, int fd, uint32_t ev, void *tag)
{
    struct epoll_event e = {.events = ev, .data.ptr = tag};
    return epoll_ctl(w->epfd, EPOLL_CTL_ADD, fd, &e);
}

static int setup(struct worker *w)
{
    if (prctl(PR_SET_PDEATHSIG, SIGTERM) < 0 || getppid() != worker_master_pid)
        return -1; /* master already gone */
    sigset_t term;
    sigemptyset(&term);
    sigaddset(&term, SIGTERM);
    w->sigfd = signalfd(-1, &term, SFD_NONBLOCK | SFD_CLOEXEC);
    w->timerfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    w->epfd = epoll_create1(EPOLL_CLOEXEC);
    if (w->sigfd < 0 || w->timerfd < 0 || w->epfd < 0)
        return -1;
    struct itimerspec its = {{1, 0}, {1, 0}};
    if (timerfd_settime(w->timerfd, 0, &its, NULL) < 0)
        return -1;
    if (add_fd(w, w->listen_fd, EPOLLIN | EPOLLEXCLUSIVE, &tag_listen) < 0 ||
        add_fd(w, w->ipc_fd, EPOLLIN, &tag_ipc) < 0 || add_fd(w, w->sigfd, EPOLLIN, &tag_sig) < 0 ||
        add_fd(w, w->timerfd, EPOLLIN, &tag_timer) < 0)
        return -1;
    return 0;
}

static void drain(int fd, size_t n)
{
    char buf[sizeof(struct signalfd_siginfo)];
    while (read(fd, buf, n) > 0)
        ;
}

void worker_main(int idx, int ipc_fd, int listen_fd, struct registry *reg,
                 const struct srv_config *c)
{
    struct worker w = {.idx = idx, .ipc_fd = ipc_fd, .listen_fd = listen_fd, .reg = reg, .cfg = c};
    reg->owner = 0; /* only the master unlinks the shared memory */
    snprintf(log_tag, sizeof log_tag, "worker-%d", idx);
    my_log_set_tag(log_tag);
    if (setup(&w) < 0) {
        MY_ERROR("worker setup failed: %s", strerror(errno));
        _exit(1);
    }
    MY_DEBUG("worker ready");

    struct epoll_event evs[MAX_EVENTS];
    while (!w.stopping) {
        int n = epoll_wait(w.epfd, evs, MAX_EVENTS, -1);
        if (n < 0 && errno != EINTR) {
            MY_ERROR("epoll_wait: %s", strerror(errno));
            break;
        }
        for (int i = 0; i < n && !w.stopping; i++) {
            void *tag = evs[i].data.ptr;
            if (tag == &tag_listen) {
                accept_all(&w);
            } else if (tag == &tag_ipc) {
                on_ipc(&w);
            } else if (tag == &tag_sig) {
                drain(w.sigfd, sizeof(struct signalfd_siginfo));
                MY_DEBUG("SIGTERM received");
                w.stopping = 1;
            } else if (tag == &tag_timer) {
                drain(w.timerfd, sizeof(uint64_t));
                sweep(&w);
            } else {
                on_conn_event(&w, tag, evs[i].events);
            }
        }
        free_graveyard(&w);
    }

    while (w.conns) {
        w.conns->helloed = 0; /* shutting down: the registry is about to go away */
        close_conn(&w, w.conns);
    }
    free_graveyard(&w);
    close(w.epfd);
    close(w.sigfd);
    close(w.timerfd);
    close(w.ipc_fd);
    close(w.listen_fd);
    MY_DEBUG("worker exiting");
    exit(0);
}
