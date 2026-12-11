#include "console.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "myrieye/log.h"
#include "myrieye/msg.h"

struct console {
    struct registry *reg;
    struct task_table *tt;
    int epfd;
    struct cclient *clients;
    uint32_t next_id;
};

struct console *console_new(struct registry *reg, struct task_table *tt, int epfd)
{
    struct console *cs = calloc(1, sizeof *cs);
    if (!cs)
        return NULL;
    cs->reg = reg;
    cs->tt = tt;
    cs->epfd = epfd;
    return cs;
}

static void close_client(struct console *cs, struct cclient *cl)
{
    epoll_ctl(cs->epfd, EPOLL_CTL_DEL, cl->c.fd, NULL);
    if (cl->prev)
        cl->prev->next = cl->next;
    else
        cs->clients = cl->next;
    if (cl->next)
        cl->next->prev = cl->prev;
    MY_DEBUG("console client %u closed", cl->c.id);
    conn_free(&cl->c);
    free(cl);
}

void console_free(struct console *cs)
{
    if (!cs)
        return;
    while (cs->clients)
        close_client(cs, cs->clients);
    free(cs);
}

int console_owns(const struct console *cs, const void *ptr)
{
    for (const struct cclient *cl = cs->clients; cl; cl = cl->next)
        if (cl == ptr)
            return 1;
    return 0;
}

int console_accept(struct console *cs, int listen_fd)
{
    for (;;) {
        int fd = accept4(listen_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EINTR || errno == ECONNABORTED)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return 0;
            MY_WARN("console accept: %s", strerror(errno));
            return -1;
        }
        struct cclient *cl = calloc(1, sizeof *cl);
        if (!cl) {
            close(fd);
            continue;
        }
        conn_init(&cl->c, fd, ++cs->next_id);
        cl->cs = cs;
        cl->events = EPOLLIN;
        struct epoll_event e = {.events = EPOLLIN, .data.ptr = cl};
        if (epoll_ctl(cs->epfd, EPOLL_CTL_ADD, fd, &e) < 0) {
            conn_free(&cl->c);
            free(cl);
            continue;
        }
        cl->next = cs->clients;
        if (cs->clients)
            cs->clients->prev = cl;
        cs->clients = cl;
        MY_DEBUG("console client %u connected", cl->c.id);
    }
}

int console_reply(struct cclient *cl, uint16_t op, uint32_t req_id, const struct my_buf *body)
{
    if (conn_queue(&cl->c, op, req_id, body) < 0) {
        MY_WARN("console client %u: output buffer full, closing", cl->c.id);
        cl->c.closing = 1;
        return -1;
    }
    return 0;
}

void console_error(struct cclient *cl, uint32_t req_id, uint16_t code, const char *msg)
{
    struct my_error e = {.code = code};
    struct my_buf b;
    snprintf(e.msg, sizeof e.msg, "%s", msg);
    my_buf_init(&b, 256);
    if (my_enc_error(&b, &e) == 0)
        console_reply(cl, MY_OP_ERROR, req_id, &b);
    my_buf_free(&b);
}

static int on_frame(struct conn *c, const struct my_hdr *h, const uint8_t *body, void *ctx)
{
    struct cclient *cl = ctx;
    (void)c;
    const struct my_handler *hd =
        my_handler_find(console_handlers, console_handlers_len, h->opcode);
    if (!hd) {
        console_error(cl, h->req_id, MY_ERR_UNSUPPORTED, my_op_name(h->opcode));
        return 0;
    }
    return hd->fn(cl, h, body);
}

void console_on_event(struct console *cs, struct cclient *cl, uint32_t events)
{
    int why = 0;
    if (events & (EPOLLIN | EPOLLHUP | EPOLLERR)) {
        if (conn_on_readable(&cl->c, on_frame, cl, &why) < 0) {
            if (why < 0 && why != -1)
                MY_INFO("console client %u: %s", cl->c.id, my_parse_strerror(why));
            if (cl->c.tx.len)
                conn_flush(&cl->c);
            close_client(cs, cl);
            return;
        }
    }
    if (cl->c.tx.len && conn_flush(&cl->c) < 0) {
        close_client(cs, cl);
        return;
    }
    uint32_t ev = (conn_wants_read(&cl->c) ? EPOLLIN : 0) | (cl->c.tx.len ? EPOLLOUT : 0);
    if (ev != cl->events) {
        struct epoll_event e = {.events = ev, .data.ptr = cl};
        epoll_ctl(cs->epfd, EPOLL_CTL_MOD, cl->c.fd, &e);
        cl->events = ev;
    }
}

/* ---- handlers ---------------------------------------------------------- */

static int on_hosts(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    static struct my_host_info page[MY_HOST_PAGE];
    struct cclient *cl = ctx;
    struct console *cs = cl->cs;
    struct my_page_req req;
    if (my_dec_page_req(body, h->body_len, &req) < 0) {
        console_error(cl, h->req_id, MY_ERR_BAD_REQUEST, "bad page request");
        return 0;
    }
    uint32_t total, n = reg_page(cs->reg, req.offset, page, MY_HOST_PAGE, &total);
    for (uint32_t i = 0; i < n; i++)
        page[i].queued = tt_queued_for(cs->tt, page[i].host_id);
    struct my_buf b;
    my_buf_init(&b, MY_MAX_BODY);
    int rc = my_enc_host_page(&b, total, page, n);
    if (rc == 0)
        rc = console_reply(cl, MY_OP_CTL_HOSTS_RESP, h->req_id, &b);
    else
        console_error(cl, h->req_id, MY_ERR_INTERNAL, "cannot encode hosts");
    my_buf_free(&b);
    return rc < 0 ? -1 : 0;
}

static int on_stats(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    struct cclient *cl = ctx;
    struct console *cs = cl->cs;
    struct reg_shared *sh = cs->reg->sh;
    struct my_stats s = {
        .total_frames = atomic_load(&sh->total_frames),
        .hellos = atomic_load(&sh->hellos),
        .heartbeats = atomic_load(&sh->heartbeats),
        .execs = atomic_load(&sh->execs),
        .active_conns = atomic_load(&sh->active_conns),
    };
    (void)body;
    reg_counts(cs->reg, &s.hosts_known, &s.hosts_online);
    tt_counts(cs->tt, &s.tasks_queued, &s.tasks_running);
    struct my_buf b;
    my_buf_init(&b, 128);
    my_enc_stats(&b, &s);
    int rc = console_reply(cl, MY_OP_CTL_STATS_RESP, h->req_id, &b);
    my_buf_free(&b);
    return rc;
}

const struct my_handler console_handlers[] = {
    {MY_OP_CTL_HOSTS, on_hosts},
    {MY_OP_CTL_STATS, on_stats},
};
const size_t console_handlers_len = sizeof console_handlers / sizeof console_handlers[0];
