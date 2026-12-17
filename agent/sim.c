#include "sim.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>

#include "agent.h"
#include "backoff.h"
#include "myrieye/clock.h"
#include "myrieye/log.h"
#include "session.h"
#include "stats.h"

#define SIM_POLL_MS 100

struct sim {
    const struct agent_config *cfg;
    struct stats st;
    atomic_int stop;
};

struct sim_thread {
    struct sim *sim;
    int idx;
    pthread_t tid;
    int started;
};

/* EXEC from the server: reply at once with "simulated: <command>". */
static int reply_exec(struct session *s, struct stats *st, const struct my_hdr *h,
                      const uint8_t *body)
{
    static __thread struct my_exec ex;
    char out[MY_MAX_CMD + 16];
    if (my_dec_exec(body, h->body_len, &ex) < 0)
        return -1;
    int n = snprintf(out, sizeof out, "simulated: %s\n", ex.command);
    struct my_exec_result r = {.task_id = ex.task_id,
                               .out = (const uint8_t *)out,
                               .out_len =
                                   (uint32_t)(n < (int)sizeof out ? n : (int)sizeof out - 1)};
    struct my_buf b;
    my_buf_init(&b, MY_MAX_BODY);
    int rc = my_enc_exec_result(&b, &r);
    if (rc == 0)
        rc = session_send(s, MY_OP_EXEC_RESULT, h->req_id, &b);
    my_buf_free(&b);
    if (rc == 0) {
        atomic_fetch_add(&st->execs, 1);
        atomic_fetch_add(&st->sent, 1);
    }
    return rc;
}

static int send_heartbeat(struct session *s, struct sim *sim, unsigned *seed, uint32_t req)
{
    struct my_metrics m = {(uint16_t)(rand_r(seed) % 1001), (uint16_t)(rand_r(seed) % 1001),
                           (uint16_t)(rand_r(seed) % 1001), my_now_ms() / 1000};
    struct my_buf b;
    my_buf_init(&b, 64);
    int rc = my_enc_metrics(&b, &m);
    if (rc == 0)
        rc = session_send(s, MY_OP_HEARTBEAT, req, &b);
    my_buf_free(&b);
    if (rc == 0)
        atomic_fetch_add(&sim->st.sent, 1);
    return rc;
}

/* One connected session: heartbeats and EXEC replies until stop (returns 0) or a lost
 * connection (returns -1). */
static int sim_session(struct sim *sim, struct session *s, unsigned *seed)
{
    const struct agent_config *c = sim->cfg;
    struct stats *st = &sim->st;
    uint32_t hb = c->hb_ms ? c->hb_ms : s->hb_interval_ms, req = 0, pending = 0;
    uint64_t next_hb = my_now_ms() + (uint64_t)(rand_r(seed) % hb), sent_us = 0;
    struct pollfd pfd = {.fd = s->fd, .events = POLLIN};
    while (!atomic_load(&sim->stop)) {
        uint64_t now = my_now_ms();
        if (now >= next_hb) {
            if (send_heartbeat(s, sim, seed, ++req) < 0)
                return -1;
            pending = req;
            sent_us = my_now_us();
            next_hb = now + hb;
        }
        int wait = (int)(next_hb - now < SIM_POLL_MS ? next_hb - now : SIM_POLL_MS);
        int n = session_pending(s) ? 1 : poll(&pfd, 1, wait);
        if (n < 0 && errno != EINTR)
            return -1;
        if (n <= 0)
            continue;
        struct my_hdr h;
        const uint8_t *body;
        if (session_recv(s, &h, &body) <= 0)
            return -1;
        atomic_fetch_add(&st->recv, 1);
        if (h.opcode == MY_OP_HEARTBEAT_ACK && h.req_id == pending) {
            stats_record(st->rtt, my_now_us() - sent_us);
            pending = 0;
        } else if (h.opcode == MY_OP_EXEC && reply_exec(s, st, &h, body) < 0) {
            return -1;
        }
    }
    return 0;
}

/* Sleeps up to ms unless the run stops; returns 1 when stopping. */
static int sim_sleep(struct sim *sim, uint32_t ms)
{
    for (uint64_t end = my_now_ms() + ms; my_now_ms() < end;) {
        if (atomic_load(&sim->stop))
            return 1;
        struct timespec ts = {0, SIM_POLL_MS * 1000000L};
        nanosleep(&ts, NULL);
    }
    return atomic_load(&sim->stop);
}

/* One simulated host: connects, runs, and reconnects with backoff like a real agent. */
static void *sim_thread_main(void *arg)
{
    struct sim_thread *th = arg;
    struct sim *sim = th->sim;
    const struct agent_config *c = sim->cfg;
    struct stats *st = &sim->st;
    struct my_hello hello;
    memset(&hello, 0, sizeof hello);
    snprintf(hello.machine_id, sizeof hello.machine_id, "%.40s-%04d", c->sim_prefix, th->idx);
    memcpy(hello.hostname, hello.machine_id, sizeof hello.hostname);
    snprintf(hello.os, sizeof hello.os, "Simulated");
    snprintf(hello.version, sizeof hello.version, "0.1-sim");

    unsigned seed = (unsigned)th->idx * 2654435761u;
    uint32_t delay = 0;
    while (!atomic_load(&sim->stop)) {
        struct session s;
        uint64_t t0 = my_now_us();
        if (session_open(&s, c, &hello, AGENT_IO_TIMEOUT_MS) < 0) {
            MY_WARN("%s: connect failed: %s", hello.machine_id, strerror(errno));
            atomic_fetch_add(&st->conn_fail, 1);
        } else {
            stats_record(st->connect, my_now_us() - t0);
            atomic_fetch_add(&st->conn_ok, 1);
            atomic_fetch_add(&st->active, 1);
            delay = 0;
            int lost = sim_session(sim, &s, &seed) < 0 && !atomic_load(&sim->stop);
            atomic_fetch_sub(&st->active, 1);
            session_close(&s);
            if (!lost)
                break;
            MY_WARN("%s: connection lost", hello.machine_id);
            atomic_fetch_add(&st->errors, 1);
        }
        delay = backoff_next(delay, &seed);
        if (sim_sleep(sim, delay))
            break;
    }
    return NULL;
}

static void raise_nofile(void)
{
    struct rlimit rl;
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur < rl.rlim_max) {
        rl.rlim_cur = rl.rlim_max;
        setrlimit(RLIMIT_NOFILE, &rl);
    }
}

int sim_run(const struct agent_config *c)
{
    static struct sim sim;
    static struct stats prev, now;
    sim.cfg = c;
    raise_nofile();
    sigset_t sigs;
    sigemptyset(&sigs);
    sigaddset(&sigs, SIGINT);
    sigaddset(&sigs, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &sigs, NULL);
    signal(SIGPIPE, SIG_IGN);

    FILE *csv = NULL;
    if (c->csv_path[0]) {
        csv = fopen(c->csv_path, "w");
        if (!csv) {
            fprintf(stderr, "csv %s: %s\n", c->csv_path, strerror(errno));
            return 1;
        }
        stats_csv_header(csv);
    }
    struct sim_thread *ths = calloc((size_t)c->sim_n, sizeof *ths);
    if (!ths) {
        if (csv)
            fclose(csv);
        return 1;
    }
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, SIM_STACK_SIZE);
    uint64_t start = my_now_ms();
    for (int i = 0; i < c->sim_n; i++) {
        ths[i] = (struct sim_thread){.sim = &sim, .idx = i};
        if (pthread_create(&ths[i].tid, &attr, sim_thread_main, &ths[i]) == 0)
            ths[i].started = 1;
        else
            atomic_fetch_add(&sim.st.conn_fail, 1);
    }
    pthread_attr_destroy(&attr);
    printf("simulating %d agents against %s:%u\n", c->sim_n, c->host, c->port);

    uint64_t last = start;
    for (;;) {
        struct timespec ts = {1, 0};
        siginfo_t si;
        int sig = sigtimedwait(&sigs, &si, &ts);
        uint64_t t = my_now_ms();
        if (sig > 0)
            break;
        stats_snapshot(&now, &sim.st);
        stats_print_tick(stdout, &now, &prev, (double)(t - start) / 1000.0,
                         (double)(t - last) / 1000.0, c->sim_n);
        if (csv)
            stats_csv_row(csv, &now, &prev, (double)(t - start) / 1000.0,
                          (double)(t - last) / 1000.0, c->sim_n);
        prev = now;
        last = t;
        if (c->duration_s && t - start >= (uint64_t)c->duration_s * 1000)
            break;
    }
    atomic_store(&sim.stop, 1);
    for (int i = 0; i < c->sim_n; i++)
        if (ths[i].started)
            pthread_join(ths[i].tid, NULL);
    free(ths);
    if (csv)
        fclose(csv);
    stats_snapshot(&now, &sim.st);
    stats_print_summary(stdout, &now, (double)(my_now_ms() - start) / 1000.0);
    return now.conn_fail == 0 ? 0 : 1;
}
