#include "myrieye/msg.h"

#include <errno.h>
#include <string.h>

const char *my_err_name(uint16_t code)
{
    static const char *const names[] = {
        [MY_ERR_PROTOCOL] = "PROTOCOL",
        [MY_ERR_UNSUPPORTED] = "UNSUPPORTED",
        [MY_ERR_AUTH] = "AUTH",
        [MY_ERR_FULL] = "FULL",
        [MY_ERR_NO_HOST] = "NO_HOST",
        [MY_ERR_TIMEOUT] = "TIMEOUT",
        [MY_ERR_WORKER_DIED] = "WORKER_DIED",
        [MY_ERR_DISCONNECTED] = "DISCONNECTED",
        [MY_ERR_EXPIRED] = "EXPIRED",
        [MY_ERR_BAD_REQUEST] = "BAD_REQUEST",
        [MY_ERR_INTERNAL] = "INTERNAL",
    };
    if (code < sizeof names / sizeof names[0] && names[code])
        return names[code];
    return "UNKNOWN";
}

const char *my_task_state_name(uint8_t s)
{
    static const char *const names[] = {"QUEUED", "SENT", "DONE", "FAILED", "TIMEOUT", "EXPIRED"};
    return s < sizeof names / sizeof names[0] ? names[s] : "UNKNOWN";
}

static int wr_done(const struct my_wr *w)
{
    if (w->err) {
        errno = w->err;
        return -1;
    }
    return 0;
}

static int rd_done(const struct my_rd *r)
{
    if (r->err) {
        errno = EPROTO;
        return -1;
    }
    return 0;
}

#define WR(body) struct my_wr w = {(body), 0}
#define RD(p, n)                                                                                   \
    struct my_rd r;                                                                                \
    my_rd_init(&r, (p), (n))

/* ---- agent messages ---- */

int my_enc_hello(struct my_buf *body, const struct my_hello *v)
{
    WR(body);
    my_wr_str(&w, v->token);
    my_wr_str(&w, v->machine_id);
    my_wr_str(&w, v->hostname);
    my_wr_str(&w, v->os);
    my_wr_str(&w, v->version);
    return wr_done(&w);
}

int my_dec_hello(const uint8_t *p, size_t n, struct my_hello *v)
{
    RD(p, n);
    my_rd_str(&r, v->token, sizeof v->token);
    my_rd_str(&r, v->machine_id, sizeof v->machine_id);
    my_rd_str(&r, v->hostname, sizeof v->hostname);
    my_rd_str(&r, v->os, sizeof v->os);
    my_rd_str(&r, v->version, sizeof v->version);
    return rd_done(&r);
}

int my_enc_hello_ack(struct my_buf *body, const struct my_hello_ack *v)
{
    WR(body);
    my_wr_u32(&w, v->host_id);
    my_wr_u32(&w, v->hb_interval_ms);
    return wr_done(&w);
}

int my_dec_hello_ack(const uint8_t *p, size_t n, struct my_hello_ack *v)
{
    RD(p, n);
    v->host_id = my_rd_u32(&r);
    v->hb_interval_ms = my_rd_u32(&r);
    return rd_done(&r);
}

static void wr_metrics(struct my_wr *w, const struct my_metrics *v)
{
    my_wr_u16(w, v->cpu_pm);
    my_wr_u16(w, v->mem_pm);
    my_wr_u16(w, v->disk_pm);
    my_wr_u64(w, v->uptime_s);
}

static void rd_metrics(struct my_rd *r, struct my_metrics *v)
{
    v->cpu_pm = my_rd_u16(r);
    v->mem_pm = my_rd_u16(r);
    v->disk_pm = my_rd_u16(r);
    v->uptime_s = my_rd_u64(r);
}

int my_enc_metrics(struct my_buf *body, const struct my_metrics *v)
{
    WR(body);
    wr_metrics(&w, v);
    return wr_done(&w);
}

int my_dec_metrics(const uint8_t *p, size_t n, struct my_metrics *v)
{
    RD(p, n);
    rd_metrics(&r, v);
    return rd_done(&r);
}

int my_enc_exec(struct my_buf *body, const struct my_exec *v)
{
    WR(body);
    my_wr_u32(&w, v->task_id);
    my_wr_u32(&w, v->timeout_ms);
    my_wr_str(&w, v->command);
    return wr_done(&w);
}

int my_dec_exec(const uint8_t *p, size_t n, struct my_exec *v)
{
    RD(p, n);
    v->task_id = my_rd_u32(&r);
    v->timeout_ms = my_rd_u32(&r);
    my_rd_str(&r, v->command, sizeof v->command);
    return rd_done(&r);
}

int my_enc_exec_result(struct my_buf *body, const struct my_exec_result *v)
{
    if (v->out_len > MY_MAX_OUTPUT) {
        errno = EMSGSIZE;
        return -1;
    }
    WR(body);
    my_wr_u32(&w, v->task_id);
    my_wr_u32(&w, (uint32_t)v->exit_code);
    my_wr_u8(&w, v->flags);
    my_wr_u32(&w, v->duration_ms);
    my_wr_bytes(&w, v->out, v->out_len);
    return wr_done(&w);
}

int my_dec_exec_result(const uint8_t *p, size_t n, struct my_exec_result *v)
{
    RD(p, n);
    v->task_id = my_rd_u32(&r);
    v->exit_code = (int32_t)my_rd_u32(&r);
    v->flags = my_rd_u8(&r);
    v->duration_ms = my_rd_u32(&r);
    v->out = my_rd_bytes(&r, &v->out_len, MY_MAX_OUTPUT);
    return rd_done(&r);
}

int my_enc_error(struct my_buf *body, const struct my_error *v)
{
    WR(body);
    my_wr_u16(&w, v->code);
    my_wr_str(&w, v->msg);
    return wr_done(&w);
}

int my_dec_error(const uint8_t *p, size_t n, struct my_error *v)
{
    RD(p, n);
    v->code = my_rd_u16(&r);
    my_rd_str(&r, v->msg, sizeof v->msg);
    return rd_done(&r);
}

/* ---- operator messages ---- */

int my_enc_stats(struct my_buf *body, const struct my_stats *v)
{
    WR(body);
    my_wr_u64(&w, v->total_frames);
    my_wr_u64(&w, v->hellos);
    my_wr_u64(&w, v->heartbeats);
    my_wr_u64(&w, v->execs);
    my_wr_u64(&w, v->active_conns);
    my_wr_u64(&w, v->hosts_known);
    my_wr_u64(&w, v->hosts_online);
    my_wr_u64(&w, v->tasks_queued);
    my_wr_u64(&w, v->tasks_running);
    return wr_done(&w);
}

int my_dec_stats(const uint8_t *p, size_t n, struct my_stats *v)
{
    RD(p, n);
    v->total_frames = my_rd_u64(&r);
    v->hellos = my_rd_u64(&r);
    v->heartbeats = my_rd_u64(&r);
    v->execs = my_rd_u64(&r);
    v->active_conns = my_rd_u64(&r);
    v->hosts_known = my_rd_u64(&r);
    v->hosts_online = my_rd_u64(&r);
    v->tasks_queued = my_rd_u64(&r);
    v->tasks_running = my_rd_u64(&r);
    return rd_done(&r);
}

int my_enc_ctl_exec(struct my_buf *body, const struct my_ctl_exec *v)
{
    if (v->n_hosts > MY_MAX_HOSTS) {
        errno = EMSGSIZE;
        return -1;
    }
    WR(body);
    my_wr_u32(&w, v->timeout_ms);
    my_wr_u8(&w, v->wait);
    my_wr_u8(&w, v->all);
    my_wr_u32(&w, v->n_hosts);
    for (uint32_t i = 0; i < v->n_hosts; i++)
        my_wr_u32(&w, v->host_ids[i]);
    my_wr_str(&w, v->command);
    return wr_done(&w);
}

int my_dec_ctl_exec(const uint8_t *p, size_t n, struct my_ctl_exec *v)
{
    RD(p, n);
    v->timeout_ms = my_rd_u32(&r);
    v->wait = my_rd_u8(&r);
    v->all = my_rd_u8(&r);
    v->n_hosts = my_rd_u32(&r);
    if (v->n_hosts > MY_MAX_HOSTS) {
        errno = EPROTO;
        return -1;
    }
    for (uint32_t i = 0; i < v->n_hosts; i++)
        v->host_ids[i] = my_rd_u32(&r);
    my_rd_str(&r, v->command, sizeof v->command);
    return rd_done(&r);
}

int my_enc_page_req(struct my_buf *body, const struct my_page_req *v)
{
    WR(body);
    my_wr_u32(&w, v->offset);
    my_wr_u32(&w, v->filter_host_id);
    return wr_done(&w);
}

int my_dec_page_req(const uint8_t *p, size_t n, struct my_page_req *v)
{
    RD(p, n);
    v->offset = my_rd_u32(&r);
    v->filter_host_id = my_rd_u32(&r);
    return rd_done(&r);
}

static void wr_host_info(struct my_wr *w, const struct my_host_info *v)
{
    my_wr_u32(w, v->host_id);
    my_wr_u8(w, v->online);
    my_wr_str(w, v->machine_id);
    my_wr_str(w, v->hostname);
    my_wr_str(w, v->os);
    my_wr_str(w, v->ip);
    wr_metrics(w, &v->m);
    my_wr_u64(w, v->connected_wall_ms);
    my_wr_u64(w, v->last_seen_wall_ms);
    my_wr_u16(w, v->queued);
}

int my_dec_host_info_rd(struct my_rd *r, struct my_host_info *v)
{
    v->host_id = my_rd_u32(r);
    v->online = my_rd_u8(r);
    my_rd_str(r, v->machine_id, sizeof v->machine_id);
    my_rd_str(r, v->hostname, sizeof v->hostname);
    my_rd_str(r, v->os, sizeof v->os);
    my_rd_str(r, v->ip, sizeof v->ip);
    rd_metrics(r, &v->m);
    v->connected_wall_ms = my_rd_u64(r);
    v->last_seen_wall_ms = my_rd_u64(r);
    v->queued = my_rd_u16(r);
    return rd_done(r);
}

int my_enc_host_page(struct my_buf *body, uint32_t total, const struct my_host_info *v, uint32_t n)
{
    WR(body);
    my_wr_u32(&w, total);
    my_wr_u32(&w, n);
    for (uint32_t i = 0; i < n; i++)
        wr_host_info(&w, &v[i]);
    return wr_done(&w);
}

static int dec_list_hdr(struct my_rd *r, uint32_t *total, uint32_t *n, uint32_t max)
{
    *total = my_rd_u32(r);
    *n = my_rd_u32(r);
    if (!r->err && *n > max)
        r->err = EPROTO;
    return rd_done(r);
}

int my_dec_host_page_hdr(struct my_rd *r, uint32_t *total, uint32_t *n)
{
    return dec_list_hdr(r, total, n, MY_HOST_PAGE);
}

static void wr_task_info(struct my_wr *w, const struct my_task_info *v)
{
    my_wr_u32(w, v->task_id);
    my_wr_u32(w, v->host_id);
    my_wr_str(w, v->hostname);
    my_wr_u8(w, v->state);
    my_wr_u16(w, v->fail_code);
    my_wr_u32(w, (uint32_t)v->exit_code);
    my_wr_u8(w, v->flags);
    my_wr_u64(w, v->created_wall_ms);
    my_wr_u64(w, v->finished_wall_ms);
    my_wr_u32(w, v->duration_ms);
    my_wr_str(w, v->command);
    my_wr_bytes(w, v->out, v->out_len);
}

int my_dec_task_info_rd(struct my_rd *r, struct my_task_info *v)
{
    v->task_id = my_rd_u32(r);
    v->host_id = my_rd_u32(r);
    my_rd_str(r, v->hostname, sizeof v->hostname);
    v->state = my_rd_u8(r);
    v->fail_code = my_rd_u16(r);
    v->exit_code = (int32_t)my_rd_u32(r);
    v->flags = my_rd_u8(r);
    v->created_wall_ms = my_rd_u64(r);
    v->finished_wall_ms = my_rd_u64(r);
    v->duration_ms = my_rd_u32(r);
    my_rd_str(r, v->command, sizeof v->command);
    v->out = my_rd_bytes(r, &v->out_len, MY_MAX_OUTPUT);
    return rd_done(r);
}

int my_enc_task_info(struct my_buf *body, const struct my_task_info *v)
{
    if (v->out_len > MY_MAX_OUTPUT) {
        errno = EMSGSIZE;
        return -1;
    }
    WR(body);
    wr_task_info(&w, v);
    return wr_done(&w);
}

int my_dec_task_info(const uint8_t *p, size_t n, struct my_task_info *v)
{
    RD(p, n);
    return my_dec_task_info_rd(&r, v);
}

int my_enc_task_list(struct my_buf *body, uint32_t total, const struct my_task_info *v, uint32_t n)
{
    WR(body);
    my_wr_u32(&w, total);
    my_wr_u32(&w, n);
    for (uint32_t i = 0; i < n; i++)
        wr_task_info(&w, &v[i]);
    return wr_done(&w);
}

int my_dec_task_list_hdr(struct my_rd *r, uint32_t *total, uint32_t *n)
{
    return dec_list_hdr(r, total, n, MY_MAX_HOSTS);
}

int my_enc_file_upload(struct my_buf *body, const struct my_file_upload *v)
{
    if (v->action < MY_FILE_BEGIN || v->action > MY_FILE_CANCEL ||
        v->data_len > MY_FILE_CHUNK_MAX || (v->data_len && !v->data) ||
        !memchr(v->path, 0, sizeof v->path)) {
        errno = EINVAL;
        return -1;
    }
    WR(body);
    my_wr_u32(&w, v->host_id);
    my_wr_u32(&w, v->transfer_id);
    my_wr_u8(&w, v->action);
    my_wr_u64(&w, v->size);
    my_wr_u64(&w, v->offset);
    my_wr_u32(&w, v->crc32);
    my_wr_u16(&w, v->mode);
    my_wr_str(&w, v->path);
    my_wr_bytes(&w, v->data, v->data_len);
    return wr_done(&w);
}

int my_dec_file_upload(const uint8_t *p, size_t n, struct my_file_upload *v)
{
    RD(p, n);
    v->host_id = my_rd_u32(&r);
    v->transfer_id = my_rd_u32(&r);
    v->action = my_rd_u8(&r);
    v->size = my_rd_u64(&r);
    v->offset = my_rd_u64(&r);
    v->crc32 = my_rd_u32(&r);
    v->mode = my_rd_u16(&r);
    my_rd_str(&r, v->path, sizeof v->path);
    v->data = my_rd_bytes(&r, &v->data_len, MY_FILE_CHUNK_MAX);
    if (v->action < MY_FILE_BEGIN || v->action > MY_FILE_CANCEL || r.off != n)
        r.err = EPROTO;
    return rd_done(&r);
}

int my_enc_file_result(struct my_buf *body, const struct my_file_result *v)
{
    WR(body);
    my_wr_u32(&w, v->host_id);
    my_wr_u32(&w, v->transfer_id);
    my_wr_u16(&w, v->code);
    return wr_done(&w);
}

int my_dec_file_result(const uint8_t *p, size_t n, struct my_file_result *v)
{
    RD(p, n);
    v->host_id = my_rd_u32(&r);
    v->transfer_id = my_rd_u32(&r);
    v->code = my_rd_u16(&r);
    if (r.off != n || v->code > MY_ERR_INTERNAL)
        r.err = EPROTO;
    return rd_done(&r);
}

int my_enc_file_download(struct my_buf *body, const struct my_file_download *v)
{
    if (v->action < MY_FILE_BEGIN || v->action > MY_FILE_CANCEL ||
        v->data_len > MY_FILE_CHUNK_MAX || (v->data_len && !v->data) ||
        !memchr(v->path, 0, sizeof v->path)) {
        errno = EINVAL;
        return -1;
    }
    WR(body);
    my_wr_u32(&w, v->host_id);
    my_wr_u32(&w, v->transfer_id);
    my_wr_u8(&w, v->action);
    my_wr_u64(&w, v->size);
    my_wr_u64(&w, v->offset);
    my_wr_u32(&w, v->crc32);
    my_wr_str(&w, v->path);
    my_wr_bytes(&w, v->data, v->data_len);
    return wr_done(&w);
}

int my_dec_file_download(const uint8_t *p, size_t n, struct my_file_download *v)
{
    RD(p, n);
    v->host_id = my_rd_u32(&r);
    v->transfer_id = my_rd_u32(&r);
    v->action = my_rd_u8(&r);
    v->size = my_rd_u64(&r);
    v->offset = my_rd_u64(&r);
    v->crc32 = my_rd_u32(&r);
    my_rd_str(&r, v->path, sizeof v->path);
    v->data = my_rd_bytes(&r, &v->data_len, MY_FILE_CHUNK_MAX);
    if (v->action < MY_FILE_BEGIN || v->action > MY_FILE_CANCEL || r.off != n)
        r.err = EPROTO;
    return rd_done(&r);
}

/* ---- groups and alerts ---- */

int my_tag_valid(const char *tag)
{
    size_t n = 0;
    for (; tag[n]; n++) {
        char c = tag[n];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                 c == '_' || c == '.' || c == '-';
        if (!ok || n + 1 >= MY_TAG_LEN)
            return 0;
    }
    return n > 0;
}

const char *my_alert_kind_name(uint8_t k)
{
    static const char *const names[] = {"offline", "cpu", "mem", "disk"};
    return k < sizeof names / sizeof names[0] ? names[k] : "unknown";
}

const char *my_alert_state_name(uint8_t s)
{
    static const char *const names[] = {"PENDING", "FIRING", "RESOLVED"};
    return s < sizeof names / sizeof names[0] ? names[s] : "UNKNOWN";
}

int my_enc_ctl_tag(struct my_buf *body, const struct my_ctl_tag *v)
{
    WR(body);
    my_wr_u8(&w, v->action);
    my_wr_u32(&w, v->host_id);
    my_wr_str(&w, v->tag);
    return wr_done(&w);
}

int my_dec_ctl_tag(const uint8_t *p, size_t n, struct my_ctl_tag *v)
{
    RD(p, n);
    v->action = my_rd_u8(&r);
    v->host_id = my_rd_u32(&r);
    my_rd_str(&r, v->tag, sizeof v->tag);
    if (!r.err && ((v->action != MY_TAG_ADD && v->action != MY_TAG_DEL) || !my_tag_valid(v->tag)))
        r.err = EPROTO;
    if (!r.err && r.off != r.len)
        r.err = EPROTO;
    return rd_done(&r);
}

int my_enc_tag_page(struct my_buf *body, uint32_t total, const struct my_host_tags *v, uint32_t n)
{
    WR(body);
    my_wr_u32(&w, total);
    my_wr_u32(&w, n);
    for (uint32_t i = 0; i < n; i++) {
        my_wr_u32(&w, v[i].host_id);
        my_wr_u8(&w, v[i].n);
        for (uint8_t k = 0; k < v[i].n && k < MY_TAGS_PER_HOST; k++)
            my_wr_str(&w, v[i].tags[k]);
    }
    return wr_done(&w);
}

int my_dec_tag_page_hdr(struct my_rd *r, uint32_t *total, uint32_t *n)
{
    return dec_list_hdr(r, total, n, MY_HOST_PAGE);
}

int my_dec_host_tags_rd(struct my_rd *r, struct my_host_tags *v)
{
    memset(v, 0, sizeof *v);
    v->host_id = my_rd_u32(r);
    v->n = my_rd_u8(r);
    if (!r->err && v->n > MY_TAGS_PER_HOST)
        r->err = EPROTO;
    for (uint8_t k = 0; !r->err && k < v->n; k++) {
        my_rd_str(r, v->tags[k], sizeof v->tags[k]);
        if (!r->err && !my_tag_valid(v->tags[k]))
            r->err = EPROTO;
    }
    return rd_done(r);
}

int my_enc_alert_list(struct my_buf *body, uint32_t total, const struct my_alert_info *v,
                      uint32_t n)
{
    WR(body);
    my_wr_u32(&w, total);
    my_wr_u32(&w, n);
    for (uint32_t i = 0; i < n; i++) {
        my_wr_u32(&w, v[i].alert_id);
        my_wr_u32(&w, v[i].host_id);
        my_wr_str(&w, v[i].hostname);
        my_wr_u8(&w, v[i].kind);
        my_wr_u8(&w, v[i].state);
        my_wr_u16(&w, v[i].value_pm);
        my_wr_u16(&w, v[i].threshold_pm);
        my_wr_u32(&w, v[i].for_ms);
        my_wr_u64(&w, v[i].started_wall_ms);
        my_wr_u64(&w, v[i].changed_wall_ms);
    }
    return wr_done(&w);
}

int my_dec_alert_list_hdr(struct my_rd *r, uint32_t *total, uint32_t *n)
{
    return dec_list_hdr(r, total, n, MY_ALERT_PAGE);
}

int my_dec_alert_info_rd(struct my_rd *r, struct my_alert_info *v)
{
    memset(v, 0, sizeof *v);
    v->alert_id = my_rd_u32(r);
    v->host_id = my_rd_u32(r);
    my_rd_str(r, v->hostname, sizeof v->hostname);
    v->kind = my_rd_u8(r);
    v->state = my_rd_u8(r);
    v->value_pm = my_rd_u16(r);
    v->threshold_pm = my_rd_u16(r);
    v->for_ms = my_rd_u32(r);
    v->started_wall_ms = my_rd_u64(r);
    v->changed_wall_ms = my_rd_u64(r);
    if (!r->err && (v->kind >= MY_ALERT_KINDS || v->state > MY_ALERT_RESOLVED))
        r->err = EPROTO;
    return rd_done(r);
}
