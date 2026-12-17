#include "agent_handlers.h"
#include "file_handlers.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

#include "ipc.h"
#include "myrieye/clock.h"
#include "myrieye/log.h"
#include "myrieye/msg.h"
#include "myrieye/net.h"
#include "worker.h"

static int on_hello(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    struct wconn *wc = ctx;
    struct worker *w = wc->w;
    struct my_hello hello;
    if (wc->helloed || my_dec_hello(body, h->body_len, &hello) < 0) {
        wconn_error(wc, h->req_id, MY_ERR_PROTOCOL, "bad hello", 1);
        return 0;
    }
    const char *key = my_keys_get(w->cfg->keys, hello.machine_id);
    if (!key || strlen(hello.token) != MY_KEY_HEX_LEN ||
        CRYPTO_memcmp(hello.token, key, MY_KEY_HEX_LEN) != 0) {
        MY_WARN("conn %u: bad token from machine %s", wc->c.id, hello.machine_id);
        wconn_error(wc, h->req_id, MY_ERR_AUTH, "bad token", 1);
        return 0;
    }
    char ip[46] = "";
    my_peer_ip(wc->c.fd, ip);
    uint32_t host_id, gen;
    if (reg_host_up(w->reg, &hello, ip, (int16_t)w->idx, getpid(), &host_id, &gen) < 0) {
        MY_WARN("conn %u: registry full, rejecting %s", wc->c.id, hello.machine_id);
        wconn_error(wc, h->req_id, MY_ERR_FULL, "host table full", 1);
        return 0;
    }
    wc->helloed = 1;
    wc->host_id = host_id;
    wc->gen = gen;
    atomic_fetch_add(&w->reg->sh->hellos, 1);
    MY_INFO("HELLO machine_id=%s host_id=%u gen=%u hostname=%s ip=%s", hello.machine_id, host_id,
            gen, hello.hostname, ip);

    struct my_hello_ack ack = {host_id, w->cfg->hb_interval_ms};
    struct my_buf b;
    my_buf_init(&b, 64);
    my_enc_hello_ack(&b, &ack);
    int rc = wconn_reply(wc, MY_OP_HELLO_ACK, h->req_id, &b);
    my_buf_free(&b);
    worker_notify_host(w, MY_OP_ROUTE_HOST_UP, host_id, gen);
    return rc;
}

static int on_heartbeat(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    struct wconn *wc = ctx;
    struct my_metrics m;
    if (my_dec_metrics(body, h->body_len, &m) < 0) {
        wconn_error(wc, h->req_id, MY_ERR_PROTOCOL, "bad heartbeat", 1);
        return 0;
    }
    if (reg_heartbeat(wc->w->reg, wc->host_id, wc->gen, &m) < 0) {
        /* a newer connection for the same machine took the slot */
        MY_INFO("conn %u: host %u replaced by a newer connection", wc->c.id, wc->host_id);
        wc->c.closing = 1;
        return 0;
    }
    atomic_fetch_add(&wc->w->reg->sh->heartbeats, 1);
    return wconn_reply(wc, MY_OP_HEARTBEAT_ACK, h->req_id, NULL);
}

/* EXEC_RESULT goes to the master as ROUTE_EXEC_RESULT: u32 host_id, then the body as is. */
static int on_exec_result(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    struct wconn *wc = ctx;
    struct my_exec_result res;
    if (my_dec_exec_result(body, h->body_len, &res) < 0) {
        wconn_error(wc, h->req_id, MY_ERR_PROTOCOL, "bad exec result", 1);
        return 0;
    }
    atomic_fetch_add(&wc->w->reg->sh->execs, 1);
    struct my_buf b;
    struct my_wr w;
    my_buf_init(&b, MY_MAX_BODY);
    w = (struct my_wr){&b, 0};
    my_wr_u32(&w, wc->host_id);
    if (w.err == 0 && my_buf_append(&b, body, h->body_len) == 0 &&
        ipc_send(wc->w->ipc_fd, MY_OP_ROUTE_EXEC_RESULT, h->req_id, &b) < 0)
        MY_WARN("cannot forward result of task %u: %s", res.task_id, strerror(errno));
    my_buf_free(&b);
    return 0;
}

const struct my_handler agent_handlers[] = {
    {MY_OP_FILE_UPLOAD_RESULT, file_on_upload_result},
    {MY_OP_FILE_DOWNLOAD, file_on_download_result},
    {MY_OP_HELLO, on_hello},
    {MY_OP_HEARTBEAT, on_heartbeat},
    {MY_OP_EXEC_RESULT, on_exec_result},
};
const size_t agent_handlers_len = sizeof agent_handlers / sizeof agent_handlers[0];
