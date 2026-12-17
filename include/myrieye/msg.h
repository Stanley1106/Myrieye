#ifndef MYRIEYE_MSG_H
#define MYRIEYE_MSG_H

#include <stddef.h>
#include <stdint.h>

#include "myrieye/buf.h"
#include "myrieye/proto.h"

#define MY_MAX_HOSTS 4096
#define MY_MAX_CMD 4096
#define MY_MAX_OUTPUT 65536
#define MY_STR 64
#define MY_HOST_PAGE 1024
#define MY_TASK_PAGE 256

enum my_err {
    MY_ERR_PROTOCOL = 1,
    MY_ERR_UNSUPPORTED,
    MY_ERR_AUTH,
    MY_ERR_FULL,
    MY_ERR_NO_HOST,
    MY_ERR_TIMEOUT,
    MY_ERR_WORKER_DIED,
    MY_ERR_DISCONNECTED,
    MY_ERR_EXPIRED,
    MY_ERR_BAD_REQUEST,
    MY_ERR_INTERNAL
};
const char *my_err_name(uint16_t code);

enum my_task_state {
    MY_TASK_QUEUED,
    MY_TASK_SENT,
    MY_TASK_DONE,
    MY_TASK_FAILED,
    MY_TASK_TIMEOUT,
    MY_TASK_EXPIRED
};
const char *my_task_state_name(uint8_t s);

#define MY_EXEC_TRUNCATED 0x01
#define MY_EXEC_TIMED_OUT 0x02

struct my_hello {
    char token[MY_STR], machine_id[MY_STR], hostname[MY_STR], os[MY_STR], version[16];
};
struct my_hello_ack {
    uint32_t host_id, hb_interval_ms;
};
struct my_metrics { /* per-mille */
    uint16_t cpu_pm, mem_pm, disk_pm;
    uint64_t uptime_s;
};
struct my_exec {
    uint32_t task_id, timeout_ms;
    char command[MY_MAX_CMD];
};
struct my_exec_result {
    uint32_t task_id;
    int32_t exit_code;
    uint8_t flags;
    uint32_t duration_ms;
    const uint8_t *out; /* borrowed */
    uint32_t out_len;
};
struct my_error {
    uint16_t code;
    char msg[128];
};
struct my_host_info {
    uint32_t host_id;
    uint8_t online;
    char machine_id[MY_STR], hostname[MY_STR], os[MY_STR], ip[46];
    struct my_metrics m;
    uint64_t connected_wall_ms, last_seen_wall_ms;
    uint16_t queued;
};
struct my_task_info {
    uint32_t task_id, host_id;
    char hostname[MY_STR];
    uint8_t state;
    uint16_t fail_code;
    int32_t exit_code;
    uint8_t flags;
    uint64_t created_wall_ms, finished_wall_ms;
    uint32_t duration_ms;
    char command[MY_MAX_CMD];
    const uint8_t *out; /* borrowed */
    uint32_t out_len;
};
struct my_stats {
    uint64_t total_frames, hellos, heartbeats, execs, active_conns, hosts_known, hosts_online,
        tasks_queued, tasks_running;
};
struct my_ctl_exec {
    uint32_t timeout_ms;
    uint8_t wait, all;
    uint32_t n_hosts;
    uint32_t host_ids[MY_MAX_HOSTS];
    char command[MY_MAX_CMD];
};
struct my_page_req {
    uint32_t offset;
    uint32_t filter_host_id; /* 0 = all */
};

/* File transfer: one sequential upload per ctl connection and agent session. */
#define MY_FILE_PATH_MAX 4096
#define MY_FILE_CHUNK_MAX 32768

enum my_file_action { MY_FILE_BEGIN = 1, MY_FILE_CHUNK, MY_FILE_FINISH, MY_FILE_CANCEL };
struct my_file_upload {
    uint32_t host_id, transfer_id;
    uint8_t action;
    uint64_t size, offset;
    uint32_t crc32;
    uint16_t mode; /* permission bits; meaningful for BEGIN */
    char path[MY_FILE_PATH_MAX];
    const uint8_t *data; /* borrowed */
    uint32_t data_len;
};
struct my_file_result {
    uint32_t host_id, transfer_id;
    uint16_t code; /* 0 on success, otherwise enum my_err */
};
struct my_file_download {
    uint32_t host_id, transfer_id;
    uint8_t action;
    uint64_t size, offset;
    uint32_t crc32;
    char path[MY_FILE_PATH_MAX];
    const uint8_t *data;
    uint32_t data_len;
};

/* Groups and alerts (0x0600 range). A tag is 1..MY_TAG_LEN-1 of [A-Za-z0-9_.-]. */
#define MY_TAG_LEN 24
#define MY_TAGS_PER_HOST 8
#define MY_ALERT_PAGE 1024

enum my_tag_action { MY_TAG_ADD = 1, MY_TAG_DEL };
struct my_ctl_tag {
    uint8_t action;
    uint32_t host_id;
    char tag[MY_TAG_LEN];
};
struct my_host_tags {
    uint32_t host_id;
    uint8_t n;
    char tags[MY_TAGS_PER_HOST][MY_TAG_LEN];
};
int my_tag_valid(const char *tag); /* 1 or 0 */

enum my_alert_kind { MY_ALERT_OFFLINE, MY_ALERT_CPU, MY_ALERT_MEM, MY_ALERT_DISK, MY_ALERT_KINDS };
enum my_alert_state { MY_ALERT_PENDING, MY_ALERT_FIRING, MY_ALERT_RESOLVED };
const char *my_alert_kind_name(uint8_t k);  /* "offline", "cpu", "mem", "disk" */
const char *my_alert_state_name(uint8_t s); /* "PENDING", "FIRING", "RESOLVED" */
struct my_alert_info {
    uint32_t alert_id, host_id;
    char hostname[MY_STR];
    uint8_t kind, state;
    uint16_t value_pm, threshold_pm; /* per-mille; 0 for offline */
    uint32_t for_ms;
    uint64_t started_wall_ms, changed_wall_ms;
};

/* my_enc_* append to body: 0 / -1 (errno). my_dec_*: 0 / -1 (errno EPROTO).
 * Decoded borrowed pointers (out) point into the input bytes. */
#define MY_MSG_DECL(name, type)                                                                    \
    int my_enc_##name(struct my_buf *body, const type *v);                                         \
    int my_dec_##name(const uint8_t *p, size_t n, type *v);
MY_MSG_DECL(file_upload, struct my_file_upload)
MY_MSG_DECL(file_result, struct my_file_result)
MY_MSG_DECL(file_download, struct my_file_download)
MY_MSG_DECL(hello, struct my_hello)
MY_MSG_DECL(hello_ack, struct my_hello_ack)
MY_MSG_DECL(metrics, struct my_metrics)
MY_MSG_DECL(exec, struct my_exec)
MY_MSG_DECL(exec_result, struct my_exec_result)
MY_MSG_DECL(error, struct my_error)
MY_MSG_DECL(stats, struct my_stats)
MY_MSG_DECL(ctl_exec, struct my_ctl_exec)
MY_MSG_DECL(page_req, struct my_page_req)
MY_MSG_DECL(task_info, struct my_task_info)
MY_MSG_DECL(ctl_tag, struct my_ctl_tag)
#undef MY_MSG_DECL

/* Lists: u32 total, u32 n, then n records. */
int my_enc_host_page(struct my_buf *body, uint32_t total, const struct my_host_info *v, uint32_t n);
int my_dec_host_page_hdr(struct my_rd *r, uint32_t *total, uint32_t *n);
int my_dec_host_info_rd(struct my_rd *r, struct my_host_info *v);
int my_enc_task_list(struct my_buf *body, uint32_t total, const struct my_task_info *v, uint32_t n);
int my_dec_task_list_hdr(struct my_rd *r, uint32_t *total, uint32_t *n);
int my_dec_task_info_rd(struct my_rd *r, struct my_task_info *v);
int my_enc_tag_page(struct my_buf *body, uint32_t total, const struct my_host_tags *v, uint32_t n);
int my_dec_tag_page_hdr(struct my_rd *r, uint32_t *total, uint32_t *n);
int my_dec_host_tags_rd(struct my_rd *r, struct my_host_tags *v);
int my_enc_alert_list(struct my_buf *body, uint32_t total, const struct my_alert_info *v,
                      uint32_t n);
int my_dec_alert_list_hdr(struct my_rd *r, uint32_t *total, uint32_t *n);
int my_dec_alert_info_rd(struct my_rd *r, struct my_alert_info *v);

#endif
