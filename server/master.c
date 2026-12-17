#include "master.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/resource.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <unistd.h>

#include "audit.h"
#include "group_handlers.h"
#include "console.h"
#include "ipc.h"
#include "myrieye/clock.h"
#include "myrieye/log.h"
#include "myrieye/net.h"
#include "myrieye/proto.h"
#include "registry.h"
#include "router.h"
#include "tasks.h"
#include "worker.h"

#define MAX_EVENTS 32
#define TICK_MS 200

#define RESPAWN_FIRST_MS 1000
#define RESPAWN_MAX_MS 30000
#define RESPAWN_RESET_AFTER_MS 60000

struct wslot {
    pid_t pid; /* 0 when not running */
    int ipc_fd;
    uint64_t started_ms, respawn_at_ms; /* respawn_at_ms 0 = no respawn pending */
    uint32_t backoff_ms;
    uint32_t events; /* epoll interest on ipc_fd; 0 once removed */
};

struct master {
    const struct srv_config *cfg;
    struct registry reg;
    int listen_fd, console_fd, epfd, sigfd, timerfd;
    struct wslot workers[SRV_MAX_WORKERS];
    struct task_table *tt;
    struct console *cs;
    struct router rt;
    int stopping;
};

static int tag_sig, tag_console, tag_timer;

static void raise_nofile(void)
{
    struct rlimit rl;
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur < rl.rlim_max) {
        rl.rlim_cur = rl.rlim_max;
        setrlimit(RLIMIT_NOFILE, &rl);
    }
}

static int spawn_worker(struct master *m, int idx)
{
    int sv[2];
    if (ipc_pair(sv) < 0)
        return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(sv[0]);
        close(sv[1]);
        return -1;
    }
    if (pid == 0) {
        close(sv[0]);
        close(m->console_fd);
        close(m->epfd);
        close(m->sigfd);
        close(m->timerfd);
        close(m->rt.audit_fd);
        console_close_fds(m->cs);
        for (int i = 0; i < m->cfg->workers; i++)
            if (m->workers[i].pid > 0)
                close(m->workers[i].ipc_fd);
        worker_main(idx, sv[1], m->listen_fd, &m->reg, m->cfg);
    }
    close(sv[1]);
    m->workers[idx].pid = pid;
    m->workers[idx].started_ms = my_now_ms();
    m->workers[idx].respawn_at_ms = 0;
    m->workers[idx].ipc_fd = sv[0];
    ipc_out_init(&m->rt.out[idx], sv[0]);
    m->workers[idx].events = EPOLLIN;
    struct epoll_event e = {.events = EPOLLIN, .data.ptr = &m->workers[idx]};
    epoll_ctl(m->epfd, EPOLL_CTL_ADD, sv[0], &e);
    MY_INFO("worker %d started (pid %d)", idx, (int)pid);
    return 0;
}

static struct wslot *slot_by_pid(struct master *m, pid_t pid)
{
    for (int i = 0; i < m->cfg->workers; i++)
        if (m->workers[i].pid == pid)
            return &m->workers[i];
    return NULL;
}

/* Takes a dead worker's hosts offline, fails their running tasks and schedules a respawn. */
static void worker_died(struct master *m, int idx, int st)
{
    static uint32_t ids[MY_MAX_HOSTS];
    struct wslot *s = &m->workers[idx];
    uint64_t now = my_now_ms();
    MY_WARN("worker %d died (%s %d)", idx, WIFSIGNALED(st) ? "signal" : "status",
            WIFSIGNALED(st) ? WTERMSIG(st) : WEXITSTATUS(st));
    size_t n = reg_worker_died(&m->reg, (int16_t)idx, ids, MY_MAX_HOSTS);
    for (size_t i = 0; i < n; i++)
        tt_fail_running(m->tt, ids[i], MY_ERR_WORKER_DIED);
    if (s->backoff_ms == 0 || now - s->started_ms >= RESPAWN_RESET_AFTER_MS)
        s->backoff_ms = RESPAWN_FIRST_MS;
    s->respawn_at_ms = now + s->backoff_ms;
    MY_INFO("worker %d: %zu hosts offline, respawn in %u ms", idx, n, s->backoff_ms);
    s->backoff_ms = s->backoff_ms * 2 > RESPAWN_MAX_MS ? RESPAWN_MAX_MS : s->backoff_ms * 2;
}

static void respawn_due(struct master *m)
{
    uint64_t now = my_now_ms();
    for (int i = 0; i < m->cfg->workers; i++) {
        struct wslot *s = &m->workers[i];
        if (s->pid == 0 && s->respawn_at_ms && now >= s->respawn_at_ms && spawn_worker(m, i) < 0) {
            MY_ERROR("respawn worker %d: %s", i, strerror(errno));
            s->respawn_at_ms = now + s->backoff_ms;
        }
    }
}

/* Reaps every exited child; returns how many workers are still running. */
static int reap(struct master *m)
{
    pid_t pid;
    int st, running = 0;
    while ((pid = waitpid(-1, &st, WNOHANG)) > 0) {
        struct wslot *s = slot_by_pid(m, pid);
        if (!s)
            continue;
        int idx = (int)(s - m->workers);
        epoll_ctl(m->epfd, EPOLL_CTL_DEL, s->ipc_fd, NULL);
        close(s->ipc_fd);
        s->pid = 0;
        s->ipc_fd = -1;
        s->events = 0;
        ipc_out_reset(&m->rt.out[idx]);
        if (!m->stopping)
            worker_died(m, idx, st);
    }
    for (int i = 0; i < m->cfg->workers; i++)
        running += m->workers[i].pid > 0;
    return running;
}

static void on_worker_msg(struct master *m, struct wslot *s)
{
    struct my_buf scratch;
    struct my_hdr h;
    const uint8_t *body;
    my_buf_init(&scratch, MY_HDR_LEN + MY_MAX_BODY);
    int rc = ipc_recv(s->ipc_fd, &scratch, &h, &body);
    if (rc <= 0) {
        /* the worker is exiting; SIGCHLD does the cleanup */
        epoll_ctl(m->epfd, EPOLL_CTL_DEL, s->ipc_fd, NULL);
        s->events = 0;
    } else if (h.opcode == MY_OP_ROUTE_HOST_UP || h.opcode == MY_OP_ROUTE_HOST_DOWN) {
        struct my_rd r;
        my_rd_init(&r, body, h.body_len);
        uint32_t host_id = my_rd_u32(&r), gen = my_rd_u32(&r);
        if (!my_rd_ok(&r))
            MY_WARN("malformed %s", my_op_name(h.opcode));
        else if (h.opcode == MY_OP_ROUTE_HOST_UP)
            router_host_up(&m->rt, host_id, gen);
        else
            router_host_down(&m->rt, host_id, gen);
    } else if (h.opcode == MY_OP_ROUTE_UPLOAD_RESULT) {
        file_upload_result(m->cs, (int)(s - m->workers), &h, body);
    } else if (h.opcode == MY_OP_ROUTE_DOWNLOAD_RESULT) {
        file_download_result(m->cs, (int)(s - m->workers), &h, body);
    } else if (h.opcode == MY_OP_ROUTE_EXEC_RESULT) {
        router_exec_result(&m->rt, body, h.body_len);
    } else {
        MY_WARN("unexpected %s from worker %d", my_op_name(h.opcode), (int)(s - m->workers));
    }
    my_buf_free(&scratch);
}

static int is_worker(struct master *m, const void *ptr)
{
    return ptr >= (void *)m->workers && ptr < (void *)(m->workers + SRV_MAX_WORKERS);
}

/* Dispatches one epoll event that is not the signalfd. */
static void on_event(struct master *m, void *ptr, uint32_t events)
{
    if (ptr == &tag_timer) {
        uint64_t ticks;
        if (read(m->timerfd, &ticks, sizeof ticks) > 0) {
            tt_tick(m->tt, my_now_ms());
            console_upload_tick(m->cs, my_now_ms());
            groups_tick(&m->rt, my_now_ms(), my_wall_ms());
            respawn_due(m);
        }
    } else if (ptr == &tag_console) {
        console_accept(m->cs, m->console_fd);
    } else if (is_worker(m, ptr)) {
        if (events & (EPOLLIN | EPOLLHUP | EPOLLERR))
            on_worker_msg(m, ptr);
    } /* EPOLLOUT alone: flush_workers() runs after every batch */
    else if (console_owns(m->cs, ptr))
        console_on_event(m->cs, ptr, events);
}

/* Sends queued frames to every worker and watches for EPOLLOUT while some remain. */
static void flush_workers(struct master *m)
{
    for (int i = 0; i < m->cfg->workers; i++) {
        struct wslot *s = &m->workers[i];
        if (s->pid <= 0 || s->events == 0)
            continue;
        int rc = ipc_out_flush(&m->rt.out[i]);
        if (rc < 0)
            MY_WARN("worker %d: ipc send: %s", i, strerror(errno));
        uint32_t want = EPOLLIN | (rc == 0 ? EPOLLOUT : 0);
        if (want != s->events) {
            struct epoll_event e = {.events = want, .data.ptr = s};
            epoll_ctl(m->epfd, EPOLL_CTL_MOD, s->ipc_fd, &e);
            s->events = want;
        }
    }
}

static void kill_all(struct master *m, int sig)
{
    for (int i = 0; i < m->cfg->workers; i++)
        if (m->workers[i].pid > 0)
            kill(m->workers[i].pid, sig);
}

/* Asks every worker to stop, waits up to the grace period, then SIGKILLs the rest.
 * A second SIGINT/SIGTERM skips the wait. */
static void shutdown_workers(struct master *m)
{
    m->stopping = 1;
    /* operators are disconnected first; only signals and workers matter from here on */
    if (m->console_fd >= 0)
        epoll_ctl(m->epfd, EPOLL_CTL_DEL, m->console_fd, NULL);
    if (m->timerfd >= 0)
        epoll_ctl(m->epfd, EPOLL_CTL_DEL, m->timerfd, NULL);
    console_free(m->cs);
    m->cs = NULL;
    m->rt.cs = NULL;
    for (int i = 0; i < m->cfg->workers; i++)
        if (m->workers[i].pid > 0 && ipc_send(m->workers[i].ipc_fd, MY_OP_SHUTDOWN, 0, NULL) < 0)
            kill(m->workers[i].pid, SIGTERM);

    uint64_t deadline = my_now_ms() + MASTER_SHUTDOWN_GRACE_MS;
    while (reap(m) > 0) {
        uint64_t now = my_now_ms();
        if (now >= deadline) {
            MY_WARN("workers did not stop within %d ms; killing them", MASTER_SHUTDOWN_GRACE_MS);
            break;
        }
        struct epoll_event ev;
        int n = epoll_wait(m->epfd, &ev, 1, (int)(deadline - now));
        if (n == 1 && ev.data.ptr == &tag_sig) {
            struct signalfd_siginfo si;
            while (read(m->sigfd, &si, sizeof si) == sizeof si)
                if (si.ssi_signo == SIGINT || si.ssi_signo == SIGTERM) {
                    MY_WARN("second signal: killing workers now");
                    deadline = 0;
                }
        } else if (n == 1 && is_worker(m, ev.data.ptr)) {
            on_worker_msg(m, ev.data.ptr);
        }
    }
    kill_all(m, SIGKILL);
    for (int i = 0; i < m->cfg->workers; i++)
        if (m->workers[i].pid > 0)
            waitpid(m->workers[i].pid, NULL, 0);
    reap(m);
}

/* Refuses to start next to a live server; a dead one's leftovers are replaced. */
static int check_not_running(const char *sock_path)
{
    int fd = my_unix_connect(sock_path);
    if (fd >= 0) {
        close(fd);
        MY_ERROR("another server is running on %s", sock_path);
        return -1;
    }
    if (access(sock_path, F_OK) == 0)
        MY_WARN("stale console socket %s found, replacing it", sock_path);
    return 0;
}

static int setup(struct master *m)
{
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGCHLD);
    if (sigprocmask(SIG_BLOCK, &set, NULL) < 0)
        return -1;
    signal(SIGPIPE, SIG_IGN);
    raise_nofile();
    m->sigfd = signalfd(-1, &set, SFD_NONBLOCK | SFD_CLOEXEC);
    m->epfd = epoll_create1(EPOLL_CLOEXEC);
    if (m->sigfd < 0 || m->epfd < 0)
        return -1;
    if (check_not_running(m->cfg->sock_path) < 0)
        return -1;
    if (reg_create(&m->reg, m->cfg->shm_name) < 0) {
        MY_ERROR("shared memory %s: %s", m->cfg->shm_name, strerror(errno));
        return -1;
    }
    m->listen_fd = my_tcp_listen(m->cfg->bind, m->cfg->port, 1024);
    if (m->listen_fd < 0) {
        MY_ERROR("listen %s:%u: %s", m->cfg->bind, m->cfg->port, strerror(errno));
        return -1;
    }
    m->console_fd = my_unix_listen(m->cfg->sock_path, 0600, 64);
    if (m->console_fd < 0) {
        MY_ERROR("console socket %s: %s", m->cfg->sock_path, strerror(errno));
        return -1;
    }
    m->rt.audit_fd = audit_open(m->cfg->audit_path);
    if (m->rt.audit_fd < 0) {
        MY_ERROR("audit log %s: %s", m->cfg->audit_path, strerror(errno));
        return -1;
    }
    m->rt.reg = &m->reg;
    if (groups_init(&m->rt, m->cfg->tags_path, m->cfg->alert_rules) < 0) {
        MY_ERROR("groups: %s", strerror(errno));
        return -1;
    }
    m->tt = m->rt.tt = tt_new(router_on_task_change, &m->rt);
    m->cs = m->rt.cs = m->tt ? console_new(&m->rt, m->epfd) : NULL;
    if (!m->cs)
        return -1;
    m->timerfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    struct itimerspec its = {{0, TICK_MS * 1000000L}, {0, TICK_MS * 1000000L}};
    if (m->timerfd < 0 || timerfd_settime(m->timerfd, 0, &its, NULL) < 0)
        return -1;
    struct epoll_event e = {.events = EPOLLIN, .data.ptr = &tag_sig};
    struct epoll_event ec = {.events = EPOLLIN, .data.ptr = &tag_console};
    struct epoll_event et = {.events = EPOLLIN, .data.ptr = &tag_timer};
    if (epoll_ctl(m->epfd, EPOLL_CTL_ADD, m->sigfd, &e) < 0 ||
        epoll_ctl(m->epfd, EPOLL_CTL_ADD, m->console_fd, &ec) < 0 ||
        epoll_ctl(m->epfd, EPOLL_CTL_ADD, m->timerfd, &et) < 0)
        return -1;
    return 0;
}

static void cleanup(struct master *m)
{
    console_free(m->cs);
    m->rt.cs = NULL;
    tt_free(m->tt);
    groups_free(&m->rt);
    for (int i = 0; i < SRV_MAX_WORKERS; i++)
        ipc_out_reset(&m->rt.out[i]);
    if (m->rt.audit_fd >= 0)
        close(m->rt.audit_fd);
    if (m->timerfd >= 0)
        close(m->timerfd);
    if (m->console_fd >= 0) {
        close(m->console_fd);
        unlink(m->cfg->sock_path);
    }
    if (m->listen_fd >= 0)
        close(m->listen_fd);
    if (m->reg.sh)
        reg_destroy(&m->reg);
    if (m->epfd >= 0)
        close(m->epfd);
    if (m->sigfd >= 0)
        close(m->sigfd);
}

int master_run(const struct srv_config *c)
{
    static struct master m;
    m = (struct master){.cfg = c,
                        .listen_fd = -1,
                        .console_fd = -1,
                        .epfd = -1,
                        .sigfd = -1,
                        .timerfd = -1,
                        .rt = {.audit_fd = -1}};
    for (int i = 0; i < SRV_MAX_WORKERS; i++)
        ipc_out_init(&m.rt.out[i], -1);
    if (setup(&m) < 0) {
        cleanup(&m);
        return 1;
    }
    worker_master_pid = getpid();
    for (int i = 0; i < c->workers; i++)
        if (spawn_worker(&m, i) < 0) {
            MY_ERROR("fork worker %d: %s", i, strerror(errno));
            shutdown_workers(&m);
            cleanup(&m);
            return 1;
        }
    MY_INFO("listening on %s:%u, console %s, %d workers", c->bind, c->port, c->sock_path,
            c->workers);

    struct epoll_event evs[MAX_EVENTS];
    while (!m.stopping) {
        int n = epoll_wait(m.epfd, evs, MAX_EVENTS, -1);
        if (n < 0 && errno != EINTR) {
            MY_ERROR("epoll_wait: %s", strerror(errno));
            break;
        }
        for (int i = 0; i < n && !m.stopping; i++) {
            if (evs[i].data.ptr == &tag_sig) {
                struct signalfd_siginfo si;
                while (read(m.sigfd, &si, sizeof si) == sizeof si) {
                    if (si.ssi_signo == SIGCHLD) {
                        reap(&m);
                    } else {
                        MY_INFO("%s received, shutting down", strsignal((int)si.ssi_signo));
                        m.stopping = 1;
                    }
                }
            } else {
                on_event(&m, evs[i].data.ptr, evs[i].events);
            }
        }
        flush_workers(&m);
    }
    shutdown_workers(&m);
    cleanup(&m);
    MY_INFO("shutdown complete");
    return 0;
}
