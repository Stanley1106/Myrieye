#include "agent.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "backoff.h"
#include "exec.h"
#include "file.h"
#include "myrieye/clock.h"
#include "myrieye/dispatch.h"
#include "myrieye/log.h"
#include "session.h"
#include "sysinfo.h"

/* One EXEC request waiting for the exec thread. */
struct job {
    uint32_t req_id, sess_gen;
    struct my_exec ex;
    struct job *next;
};

struct real {
    const struct agent_config *cfg;
    struct my_hello hello;
    pthread_mutex_t mu;
    pthread_cond_t cv; /* CLOCK_MONOTONIC */
    int stop;          /* SIGINT/SIGTERM received */
    struct session *cur;
    int alive;         /* cur is usable */
    uint32_t sess_gen; /* bumped for every session; results go only to their own session */
    struct job *jobs_head, *jobs_tail; /* FIFO, guarded by mu, signalled on cv */
    struct file_upload *upload;        /* receive thread only; cleared at session end */
    struct file_download *download;
    uint32_t download_id;
    uint32_t upload_id;
    uint64_t upload_deadline_ms;
    sigset_t sigs;
};

/* ---- frames from the server -------------------------------------------- */

static int rx_heartbeat_ack(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    (void)ctx;
    (void)h;
    (void)body;
    return 0;
}

static int rx_error(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    struct my_error e;
    (void)ctx;
    if (my_dec_error(body, h->body_len, &e) == 0)
        MY_WARN("server error %s: %s", my_err_name(e.code), e.msg);
    return 0;
}

static int rx_exec(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    struct real *r = ctx;
    struct job *j = calloc(1, sizeof *j);
    if (!j)
        return 0;
    if (my_dec_exec(body, h->body_len, &j->ex) < 0) {
        MY_WARN("malformed EXEC request %u", h->req_id);
        free(j);
        return 0;
    }
    j->req_id = h->req_id;
    pthread_mutex_lock(&r->mu);
    j->sess_gen = r->sess_gen;
    if (r->jobs_tail)
        r->jobs_tail->next = j;
    else
        r->jobs_head = j;
    r->jobs_tail = j;
    pthread_cond_broadcast(&r->cv);
    pthread_mutex_unlock(&r->mu);
    return 0;
}

static int rx_upload(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    struct real *r = ctx;
    struct my_file_upload v;
    if (my_dec_file_upload(body, h->body_len, &v) < 0) {
        errno = EPROTO;
        return -1;
    }
    struct my_file_result result = {r->cur->host_id, v.transfer_id, 0};
    int rc = -1;
    if (v.host_id != r->cur->host_id || !v.transfer_id) {
        result.code = MY_ERR_BAD_REQUEST;
    } else if (v.action == MY_FILE_BEGIN) {
        if (r->upload) {
            result.code = MY_ERR_FULL;
        } else {
            rc = file_upload_begin(&r->upload, v.path, v.size, v.crc32, v.mode);
            if (rc == 0)
                r->upload_id = v.transfer_id;
        }
    } else if (!r->upload || r->upload_id != v.transfer_id) {
        result.code = MY_ERR_BAD_REQUEST;
    } else {
        if (v.action == MY_FILE_CHUNK)
            rc = file_upload_write(r->upload, v.offset, v.data, v.data_len, v.crc32);
        else if (v.action == MY_FILE_FINISH)
            rc = file_upload_finish(r->upload);
        else
            rc = 0; /* CANCEL */
        int saved_errno = errno;
        if (rc < 0 || v.action == MY_FILE_FINISH || v.action == MY_FILE_CANCEL) {
            file_upload_free(r->upload);
            r->upload = NULL;
            r->upload_id = 0;
        }
        errno = saved_errno;
    }
    if (rc < 0 && !result.code)
        result.code = errno == EINVAL || errno == EBADMSG || errno == EFBIG ? MY_ERR_BAD_REQUEST
                                                                            : MY_ERR_INTERNAL;
    if (r->upload && rc == 0)
        r->upload_deadline_ms = my_now_ms() + 30000;
    struct my_buf b;
    my_buf_init(&b, 32);
    rc = my_enc_file_result(&b, &result);
    if (rc == 0)
        rc = session_send(r->cur, MY_OP_FILE_UPLOAD_RESULT, h->req_id, &b);
    my_buf_free(&b);
    return rc;
}

static int rx_download(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    struct real *r = ctx;
    struct my_file_download v;
    if (my_dec_file_download(body, h->body_len, &v) < 0 || v.host_id != r->cur->host_id ||
        !v.transfer_id) {
        errno = EPROTO;
        return -1;
    }
    if (v.action == MY_FILE_CANCEL) {
        if (r->download && r->download_id == v.transfer_id) {
            file_download_free(r->download);
            r->download = NULL;
            r->download_id = 0;
        }
        return 0;
    }
    if (v.action != MY_FILE_BEGIN || r->download) {
        errno = EPROTO;
        return -1;
    }
    if (file_download_begin(&r->download, v.path) < 0) {
        struct my_file_download e = {
            .host_id = v.host_id, .transfer_id = v.transfer_id, .action = MY_FILE_CANCEL};
        struct my_buf b;
        my_buf_init(&b, 64);
        my_enc_file_download(&b, &e);
        int rc = session_send(r->cur, MY_OP_FILE_DOWNLOAD, h->req_id, &b);
        my_buf_free(&b);
        return rc;
    }
    r->download_id = v.transfer_id;
    uint8_t buf[MY_FILE_CHUNK_MAX];
    size_t n;
    uint64_t off;
    uint32_t crc;
    struct my_file_download out = {.host_id = v.host_id,
                                   .transfer_id = v.transfer_id,
                                   .action = MY_FILE_BEGIN,
                                   .size = r->download->size,
                                   .crc32 = r->download->crc32};
    struct my_buf b;
    my_buf_init(&b, MY_MAX_BODY);
    my_enc_file_download(&b, &out);
    if (session_send(r->cur, MY_OP_FILE_DOWNLOAD, h->req_id, &b) < 0) {
        my_buf_free(&b);
        file_download_free(r->download);
        r->download = NULL;
        return -1;
    }
    for (;;) {
        if (file_download_read(r->download, buf, sizeof buf, &n, &off, &crc) < 0)
            break;
        out = (struct my_file_download){.host_id = v.host_id,
                                        .transfer_id = v.transfer_id,
                                        .action = n ? MY_FILE_CHUNK : MY_FILE_FINISH,
                                        .offset = off,
                                        .crc32 = crc,
                                        .data = buf,
                                        .data_len = (uint32_t)n};
        my_buf_clear(&b);
        my_enc_file_download(&b, &out);
        if (session_send(r->cur, MY_OP_FILE_DOWNLOAD, h->req_id, &b) < 0)
            break;
        if (!n)
            break;
    }
    my_buf_free(&b);
    file_download_free(r->download);
    r->download = NULL;
    r->download_id = 0;
    return 0;
}

static const struct my_handler agent_rx[] = {
    {MY_OP_FILE_UPLOAD, rx_upload},
    {MY_OP_FILE_DOWNLOAD, rx_download},
    {MY_OP_HEARTBEAT_ACK, rx_heartbeat_ack},
    {MY_OP_ERROR, rx_error},
    {MY_OP_EXEC, rx_exec},
};

/* ---- threads ----------------------------------------------------------- */

static void deadline_in(struct timespec *ts, uint32_t ms)
{
    clock_gettime(CLOCK_MONOTONIC, ts);
    ts->tv_sec += ms / 1000;
    ts->tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) {
        ts->tv_sec++;
        ts->tv_nsec -= 1000000000L;
    }
}

/* Wakes everything that waits on the current session or the stop flag. Caller holds mu. */
static void kick_locked(struct real *r)
{
    if (r->cur && r->alive)
        shutdown(r->cur->fd, SHUT_RDWR);
    r->alive = 0;
    pthread_cond_broadcast(&r->cv);
}

static void *signal_thread(void *arg)
{
    struct real *r = arg;
    int sig;
    sigwait(&r->sigs, &sig);
    MY_INFO("%s received, stopping", strsignal(sig));
    pthread_mutex_lock(&r->mu);
    r->stop = 1;
    kick_locked(r);
    pthread_mutex_unlock(&r->mu);
    return NULL;
}

static void *heartbeat_thread(void *arg)
{
    struct real *r = arg;
    struct cpu_sample cpu = {0, 0};
    struct my_metrics m;
    struct my_buf b;
    uint32_t req = 1;
    my_buf_init(&b, 64);
    sysinfo_metrics(&cpu, &m); /* prime the CPU sample */
    pthread_mutex_lock(&r->mu);
    struct session *s = r->cur;
    while (r->alive) {
        struct timespec ts;
        deadline_in(&ts, s->hb_interval_ms);
        while (r->alive && pthread_cond_timedwait(&r->cv, &r->mu, &ts) != ETIMEDOUT)
            ;
        if (!r->alive)
            break;
        pthread_mutex_unlock(&r->mu);
        my_buf_clear(&b);
        int rc = sysinfo_metrics(&cpu, &m) == 0 ? my_enc_metrics(&b, &m) : -1;
        if (rc == 0)
            rc = session_send(s, MY_OP_HEARTBEAT, ++req, &b);
        pthread_mutex_lock(&r->mu);
        if (rc < 0 && r->alive) {
            MY_WARN("heartbeat send failed: %s", strerror(errno));
            kick_locked(r);
        }
    }
    pthread_mutex_unlock(&r->mu);
    my_buf_free(&b);
    return NULL;
}

/* Runs queued EXEC jobs one at a time and sends each result to the session it came from. */
static void *exec_thread(void *arg)
{
    struct real *r = arg;
    struct my_buf b;
    my_buf_init(&b, MY_HDR_LEN + MY_MAX_BODY);
    pthread_mutex_lock(&r->mu);
    for (;;) {
        while (!r->stop && !r->jobs_head)
            pthread_cond_wait(&r->cv, &r->mu);
        if (r->stop)
            break;
        struct job *j = r->jobs_head;
        r->jobs_head = j->next;
        if (!r->jobs_head)
            r->jobs_tail = NULL;
        pthread_mutex_unlock(&r->mu);

        MY_INFO("exec task=%u: %s", j->ex.task_id, j->ex.command);
        struct exec_out o;
        struct my_exec_result res = {.task_id = j->ex.task_id};
        if (exec_run(j->ex.command, j->ex.timeout_ms, &o) == 0) {
            res.exit_code = o.exit_code;
            res.flags = o.flags;
            res.duration_ms = o.duration_ms;
            res.out = o.out;
            res.out_len = o.out_len;
        } else {
            static const char msg[] = "agent: cannot start command\n";
            MY_WARN("task %u: cannot start command: %s", j->ex.task_id, strerror(errno));
            memset(&o, 0, sizeof o);
            res.exit_code = 127;
            res.out = (const uint8_t *)msg;
            res.out_len = sizeof msg - 1;
        }
        MY_INFO("task %u finished: exit=%d flags=%u in %u ms", res.task_id, res.exit_code,
                res.flags, res.duration_ms);
        my_buf_clear(&b);
        int enc = my_enc_exec_result(&b, &res);
        exec_out_free(&o);

        pthread_mutex_lock(&r->mu);
        /* hold mu so the session cannot be closed under us */
        if (enc == 0 && r->alive && r->sess_gen == j->sess_gen &&
            session_send(r->cur, MY_OP_EXEC_RESULT, j->req_id, &b) < 0) {
            MY_WARN("cannot send result of task %u: %s", res.task_id, strerror(errno));
            kick_locked(r);
        }
        free(j);
    }
    pthread_mutex_unlock(&r->mu);
    my_buf_free(&b);
    return NULL;
}

/* Drops jobs from a session that has ended; the server fails those tasks itself. */
static void drop_jobs_locked(struct real *r)
{
    while (r->jobs_head) {
        struct job *j = r->jobs_head;
        r->jobs_head = j->next;
        free(j);
    }
    r->jobs_tail = NULL;
}

/* ---- main loop --------------------------------------------------------- */

/* Sleeps up to ms; returns 1 if a stop was requested. */
static int wait_or_stop(struct real *r, uint32_t ms)
{
    struct timespec ts;
    deadline_in(&ts, ms);
    pthread_mutex_lock(&r->mu);
    while (!r->stop && pthread_cond_timedwait(&r->cv, &r->mu, &ts) != ETIMEDOUT)
        ;
    int stop = r->stop;
    pthread_mutex_unlock(&r->mu);
    return stop;
}

static void run_session(struct real *r, struct session *s)
{
    pthread_t hb;
    pthread_mutex_lock(&r->mu);
    r->cur = s;
    r->alive = !r->stop;
    r->sess_gen++;
    pthread_mutex_unlock(&r->mu);
    if (pthread_create(&hb, NULL, heartbeat_thread, r) != 0) {
        MY_ERROR("cannot start heartbeat thread");
        goto out;
    }
    for (;;) {
        struct my_hdr h;
        const uint8_t *body;
        int rc = session_recv(s, &h, &body);
        if (rc <= 0) {
            pthread_mutex_lock(&r->mu);
            if (r->alive)
                MY_WARN("connection lost: %s", rc == 0    ? "server closed it"
                                               : rc == -1 ? strerror(errno)
                                                          : my_parse_strerror(rc + 100));
            pthread_mutex_unlock(&r->mu);
            break;
        }
        if (r->upload && my_now_ms() >= r->upload_deadline_ms) {
            file_upload_free(r->upload);
            r->upload = NULL;
            r->upload_id = 0;
        }
        const struct my_handler *hd =
            my_handler_find(agent_rx, sizeof agent_rx / sizeof *agent_rx, h.opcode);
        if (!hd)
            MY_DEBUG("ignoring %s", my_op_name(h.opcode));
        else if (hd->fn(r, &h, body) < 0)
            break;
    }
    pthread_mutex_lock(&r->mu);
    kick_locked(r);
    pthread_mutex_unlock(&r->mu);
    pthread_join(hb, NULL);
out:
    file_upload_free(r->upload);
    r->upload = NULL;
    r->upload_id = 0;
    pthread_mutex_lock(&r->mu);
    r->cur = NULL;
    r->alive = 0;
    drop_jobs_locked(r);
    pthread_mutex_unlock(&r->mu);
}

int agent_run_real(const struct agent_config *c)
{
    static struct real r;
    r = (struct real){.cfg = c};
    if (sysinfo_identity(r.hello.machine_id, r.hello.hostname, r.hello.os) < 0) {
        MY_ERROR("cannot read host identity: %s", strerror(errno));
        return 1;
    }
    if (c->machine_id[0])
        memcpy(r.hello.machine_id, c->machine_id, sizeof r.hello.machine_id);
    snprintf(r.hello.version, sizeof r.hello.version, "0.1");

    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&r.cv, &ca);
    pthread_condattr_destroy(&ca);
    pthread_mutex_init(&r.mu, NULL);
    sigemptyset(&r.sigs);
    sigaddset(&r.sigs, SIGINT);
    sigaddset(&r.sigs, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &r.sigs, NULL);
    signal(SIGPIPE, SIG_IGN);
    pthread_t st, et;
    if (pthread_create(&st, NULL, signal_thread, &r) != 0)
        return 1;
    if (pthread_create(&et, NULL, exec_thread, &r) != 0) {
        MY_ERROR("cannot start exec thread");
        pthread_kill(st, SIGTERM);
        pthread_join(st, NULL);
        return 1;
    }

    unsigned seed = (unsigned)(my_now_us() ^ (uint64_t)getpid());
    uint32_t delay = 0;
    while (!r.stop) {
        struct session s;
        if (session_open(&s, c, &r.hello, AGENT_IO_TIMEOUT_MS) == 0) {
            MY_INFO("connected to %s:%u as host %u (heartbeat %u ms)", c->host, c->port, s.host_id,
                    s.hb_interval_ms);
            delay = 0;
            run_session(&r, &s);
            session_close(&s);
        } else {
            MY_WARN("connect to %s:%u failed: %s", c->host, c->port, strerror(errno));
        }
        delay = backoff_next(delay, &seed);
        if (r.stop)
            break;
        MY_INFO("reconnecting in %u ms", delay);
        if (wait_or_stop(&r, delay))
            break;
    }
    pthread_join(st, NULL);
    pthread_join(et, NULL);
    pthread_mutex_lock(&r.mu);
    drop_jobs_locked(&r);
    pthread_mutex_unlock(&r.mu);
    pthread_cond_destroy(&r.cv);
    pthread_mutex_destroy(&r.mu);
    MY_INFO("agent stopped");
    return 0;
}
