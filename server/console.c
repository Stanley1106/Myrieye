#include "console.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "group_handlers.h"
#include "myrieye/clock.h"
#include "myrieye/log.h"
#include "myrieye/msg.h"

/* An exec request with wait=1: replied once every task in it is final. Final results are
 * copied as they arrive, because finished tasks are evicted from the table later. */
struct waiter {
    struct cclient *cl;
    uint32_t req_id, n, left;
    int with_output;
    uint32_t *ids;
    struct my_task_info *done; /* done[i] is valid once tasks ids[i] finished */
    uint8_t *out;              /* output of a single-host request */
    struct waiter *next;
};

struct console {
    struct router *rt;
    struct registry *reg;
    struct task_table *tt;
    int epfd;
    struct cclient *clients;
    struct waiter *waiters;
    uint32_t next_id;
};

struct console *console_new(struct router *rt, int epfd)
{
    struct console *cs = calloc(1, sizeof *cs);
    if (!cs)
        return NULL;
    cs->rt = rt;
    cs->reg = rt->reg;
    cs->tt = rt->tt;
    cs->epfd = epfd;
    return cs;
}

static void waiter_free(struct waiter *wt)
{
    free(wt->ids);
    free(wt->done);
    free(wt->out);
    free(wt);
}

/* Drops the client's waiters; their tasks keep running and are still audited. */
static void drop_waiters(struct console *cs, struct cclient *cl)
{
    for (struct waiter **pp = &cs->waiters; *pp;) {
        struct waiter *wt = *pp;
        if (wt->cl == cl) {
            *pp = wt->next;
            waiter_free(wt);
        } else {
            pp = &wt->next;
        }
    }
}

static void close_client(struct console *cs, struct cclient *cl)
{
    file_upload_disconnect(cl);
    file_download_disconnect(cl);
    drop_waiters(cs, cl);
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

/* Flushes and re-arms a client after a reply was queued outside its own event. */
static void kick_client(struct console *cs, struct cclient *cl)
{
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

void console_close_fds(struct console *cs)
{
    if (!cs)
        return;
    for (struct cclient *cl = cs->clients; cl; cl = cl->next)
        close(cl->c.fd);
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
    kick_client(cs, cl);
}

/* ---- task records ------------------------------------------------------ */

/* Fills a wire record from a task. out stays borrowed from the task. */
static void task_info(const struct task *t, struct my_task_info *o, int with_output, size_t cmd_max)
{
    memset(o, 0, sizeof *o);
    o->task_id = t->id;
    o->host_id = t->host_id;
    memcpy(o->hostname, t->hostname, sizeof o->hostname);
    o->state = t->state;
    o->fail_code = t->fail_code;
    o->exit_code = t->exit_code;
    o->flags = t->flags;
    o->created_wall_ms = t->created_wall_ms;
    o->finished_wall_ms = t->finished_wall_ms;
    o->duration_ms = t->duration_ms;
    size_t n = strnlen(t->command, cmd_max < sizeof o->command ? cmd_max : sizeof o->command - 1);
    memcpy(o->command, t->command, n);
    if (with_output) {
        o->out = t->out;
        o->out_len = t->out_len;
    }
}

static int reply_task_list(struct cclient *cl, uint16_t op, uint32_t req_id, uint32_t total,
                           const struct my_task_info *v, uint32_t n)
{
    struct my_buf b;
    my_buf_init(&b, MY_MAX_BODY);
    int rc = my_enc_task_list(&b, total, v, n);
    if (rc == 0)
        rc = console_reply(cl, op, req_id, &b);
    else
        console_error(cl, req_id, MY_ERR_INTERNAL, "reply too large");
    my_buf_free(&b);
    return rc;
}

void console_task_final(struct console *cs, const struct task *t)
{
    for (struct waiter **pp = &cs->waiters; *pp;) {
        struct waiter *wt = *pp;
        int hit = 0;
        for (uint32_t i = 0; i < wt->n; i++)
            if (wt->ids[i] == t->id && wt->done[i].task_id == 0) {
                task_info(t, &wt->done[i], 0, wt->n == 1 ? MY_MAX_CMD : CONSOLE_CMD_LIST_MAX);
                if (wt->with_output && t->out_len) {
                    wt->out = malloc(t->out_len);
                    if (wt->out) {
                        memcpy(wt->out, t->out, t->out_len);
                        wt->done[i].out = wt->out;
                        wt->done[i].out_len = t->out_len;
                    }
                }
                wt->left--;
                hit = 1;
            }
        if (!hit || wt->left) {
            pp = &wt->next;
            continue;
        }
        *pp = wt->next;
        reply_task_list(wt->cl, MY_OP_CTL_EXEC_RESP, wt->req_id, wt->n, wt->done, wt->n);
        wt->cl->reply_ready = 1;
        waiter_free(wt);
    }
    /* Flush only now: a failed flush closes the client and frees its other waiters, which the
     * walk above may still have been pointing into. */
    for (struct cclient *cl = cs->clients, *n; cl; cl = n) {
        n = cl->next;
        if (cl->reply_ready) {
            cl->reply_ready = 0;
            kick_client(cs, cl);
        }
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

/* Validates the request and resolves the host list; returns 0 or replies with an error. */
static int exec_hosts(struct cclient *cl, uint32_t req_id, const struct my_ctl_exec *x,
                      uint32_t *ids, uint32_t *n)
{
    struct console *cs = cl->cs;
    if (x->command[0] == '\0' || x->timeout_ms == 0 || x->timeout_ms > CONSOLE_MAX_TIMEOUT_MS ||
        (!x->all && x->n_hosts == 0)) {
        console_error(cl, req_id, MY_ERR_BAD_REQUEST, "need a command, hosts and a timeout");
        return -1;
    }
    if (x->all) {
        *n = (uint32_t)reg_online_ids(cs->reg, ids, MY_MAX_HOSTS);
        if (*n == 0) {
            console_error(cl, req_id, MY_ERR_NO_HOST, "no hosts online");
            return -1;
        }
        return 0;
    }
    *n = 0;
    for (uint32_t i = 0; i < x->n_hosts; i++) {
        uint32_t id = x->host_ids[i], dup = 0;
        if (reg_lookup(cs->reg, id, NULL, NULL, NULL) < 0) {
            char msg[64];
            snprintf(msg, sizeof msg, "unknown host %u", id);
            console_error(cl, req_id, MY_ERR_NO_HOST, msg);
            return -1;
        }
        for (uint32_t j = 0; j < *n; j++)
            dup |= ids[j] == id;
        if (!dup)
            ids[(*n)++] = id;
    }
    return 0;
}

static int on_exec(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    static struct my_ctl_exec x;
    static uint32_t ids[MY_MAX_HOSTS];
    struct cclient *cl = ctx;
    struct console *cs = cl->cs;
    uint32_t n;
    if (my_dec_ctl_exec(body, h->body_len, &x) < 0) {
        console_error(cl, h->req_id, MY_ERR_BAD_REQUEST, "bad exec request");
        return 0;
    }
    if (exec_hosts(cl, h->req_id, &x, ids, &n) < 0)
        return 0;

    struct waiter *wt = calloc(1, sizeof *wt);
    if (wt) {
        wt->ids = calloc(n, sizeof *wt->ids);
        wt->done = calloc(n, sizeof *wt->done);
    }
    if (!wt || !wt->ids || !wt->done) {
        if (wt)
            waiter_free(wt);
        console_error(cl, h->req_id, MY_ERR_INTERNAL, "out of memory");
        return 0;
    }
    if (tt_can_create(cs->tt, ids, n) < 0) { /* all or nothing: no partial batches */
        console_error(cl, h->req_id, MY_ERR_FULL, "task queue full");
        waiter_free(wt);
        return 0;
    }
    uint64_t now = my_now_ms();
    for (uint32_t i = 0; i < n; i++) {
        struct my_host_info hi;
        reg_lookup(cs->reg, ids[i], &hi, NULL, NULL);
        struct task *t =
            tt_create(cs->tt, ids[i], hi.hostname, hi.machine_id, x.command, x.timeout_ms, now);
        if (!t) { /* out of memory: run what was created rather than strand it */
            for (uint32_t j = 0; j < i; j++)
                router_dispatch(cs->rt, ids[j]);
            console_error(cl, h->req_id, MY_ERR_INTERNAL, "out of memory; see tasks");
            waiter_free(wt);
            return 0;
        }
        wt->ids[wt->n++] = t->id;
    }
    for (uint32_t i = 0; i < n; i++)
        router_dispatch(cs->rt, ids[i]);

    if (x.wait) {
        wt->cl = cl;
        wt->req_id = h->req_id;
        wt->left = wt->n;
        wt->with_output = n == 1;
        wt->next = cs->waiters;
        cs->waiters = wt;
        return 0;
    }
    for (uint32_t i = 0; i < wt->n; i++)
        task_info(tt_get(cs->tt, wt->ids[i]), &wt->done[i], 0,
                  n == 1 ? MY_MAX_CMD : CONSOLE_CMD_LIST_MAX);
    int rc = reply_task_list(cl, MY_OP_CTL_EXEC_RESP, h->req_id, wt->n, wt->done, wt->n);
    waiter_free(wt);
    return rc;
}

static int on_tasks(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    static const struct task *page[MY_TASK_PAGE];
    static struct my_task_info out[MY_TASK_PAGE];
    struct cclient *cl = ctx;
    struct my_page_req req;
    if (my_dec_page_req(body, h->body_len, &req) < 0) {
        console_error(cl, h->req_id, MY_ERR_BAD_REQUEST, "bad page request");
        return 0;
    }
    uint32_t total,
        n = tt_page(cl->cs->tt, req.filter_host_id, req.offset, page, MY_TASK_PAGE, &total);
    for (uint32_t i = 0; i < n; i++)
        task_info(page[i], &out[i], 0, CONSOLE_CMD_LIST_MAX);
    return reply_task_list(cl, MY_OP_CTL_TASKS_RESP, h->req_id, total, out, n);
}

static int on_task(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    static struct my_task_info info;
    struct cclient *cl = ctx;
    struct my_rd r;
    my_rd_init(&r, body, h->body_len);
    uint32_t id = my_rd_u32(&r);
    const struct task *t = my_rd_ok(&r) && r.off == r.len ? tt_get(cl->cs->tt, id) : NULL;
    if (!t) {
        console_error(cl, h->req_id, MY_ERR_BAD_REQUEST, "unknown or expired task id");
        return 0;
    }
    task_info(t, &info, 1, MY_MAX_CMD);
    struct my_buf b;
    my_buf_init(&b, MY_MAX_BODY);
    int rc = my_enc_task_info(&b, &info);
    if (rc == 0)
        rc = console_reply(cl, MY_OP_CTL_TASK_RESP, h->req_id, &b);
    my_buf_free(&b);
    return rc;
}

const struct my_handler console_handlers[] = {
    {MY_OP_FILE_UPLOAD, file_on_upload}, {MY_OP_CTL_HOSTS, on_hosts},
    {MY_OP_FILE_DOWNLOAD, file_on_download},
    {MY_OP_CTL_EXEC, on_exec},           {MY_OP_CTL_STATS, on_stats},
    {MY_OP_CTL_TASKS, on_tasks},         {MY_OP_CTL_TASK, on_task},
    {MY_OP_CTL_TAG, group_on_tag},       {MY_OP_CTL_TAGS, group_on_tags},
    {MY_OP_CTL_ALERTS, group_on_alerts},
};
const size_t console_handlers_len = sizeof console_handlers / sizeof console_handlers[0];

struct router *console_router(struct console *cs)
{
    return cs->rt;
}

struct cclient *console_client(struct console *cs, uint32_t id)
{
    for (struct cclient *cl = cs->clients; cl; cl = cl->next)
        if (cl->c.id == id)
            return cl;
    return NULL;
}

void console_wake(struct cclient *cl)
{
    kick_client(cl->cs, cl);
}

void console_upload_tick(struct console *cs, uint64_t now)
{
    for (struct cclient *cl = cs->clients, *next; cl; cl = next) {
        next = cl->next;
        file_upload_tick(cl, now);
    }
}
