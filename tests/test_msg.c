#include "myrieye/msg.h"

#include <stdlib.h>

#include "t.h"

#define ENC_DEC(enc, dec, in, out)                                                                 \
    do {                                                                                           \
        struct my_buf b_;                                                                          \
        my_buf_init(&b_, MY_MAX_BODY);                                                             \
        T_EQ_I(enc(&b_, (in)), 0);                                                                 \
        T_EQ_I(dec(my_buf_ptr(&b_), b_.len, (out)), 0);                                            \
        my_buf_free(&b_);                                                                          \
    } while (0)

static void test_msg_hello_roundtrip(void)
{
    struct my_hello a = {.token = "tok",
                         .machine_id = "mid",
                         .hostname = "host-1",
                         .os = "Linux",
                         .version = "0.1.0"},
                    b;
    ENC_DEC(my_enc_hello, my_dec_hello, &a, &b);
    T_EQ_STR(b.token, "tok");
    T_EQ_STR(b.machine_id, "mid");
    T_EQ_STR(b.hostname, "host-1");
    T_EQ_STR(b.os, "Linux");
    T_EQ_STR(b.version, "0.1.0");
}

static void test_msg_hello_long_field_rejected(void)
{
    struct my_hello a = {.token = "t", .machine_id = "m", .os = "o", .version = "v"}, b;
    memset(a.hostname, 'h', 63);
    ENC_DEC(my_enc_hello, my_dec_hello, &a, &b);
    T_EQ_U(strlen(b.hostname), 63u);

    struct my_buf w;
    struct my_wr wr = {&w, 0};
    char h64[65];
    memset(h64, 'h', 64);
    h64[64] = '\0';
    my_buf_init(&w, 4096);
    my_wr_str(&wr, "t");
    my_wr_str(&wr, "m");
    my_wr_str(&wr, h64);
    my_wr_str(&wr, "o");
    my_wr_str(&wr, "v");
    T_EQ_I(my_dec_hello(my_buf_ptr(&w), w.len, &b), -1);
    my_buf_free(&w);
}

static void test_msg_hello_ack_roundtrip(void)
{
    struct my_hello_ack a = {7, 5000}, b;
    ENC_DEC(my_enc_hello_ack, my_dec_hello_ack, &a, &b);
    T_EQ_U(b.host_id, 7u);
    T_EQ_U(b.hb_interval_ms, 5000u);
}

static void test_msg_metrics_roundtrip(void)
{
    struct my_metrics a = {123, 456, 1000, 86400ull * 400}, b;
    ENC_DEC(my_enc_metrics, my_dec_metrics, &a, &b);
    T_EQ_U(b.cpu_pm, 123u);
    T_EQ_U(b.mem_pm, 456u);
    T_EQ_U(b.disk_pm, 1000u);
    T_EQ_U(b.uptime_s, 86400ull * 400);
}

static void test_msg_exec_roundtrip(void)
{
    struct my_exec a = {.task_id = 9, .timeout_ms = 30000, .command = "df -h /"}, b;
    ENC_DEC(my_enc_exec, my_dec_exec, &a, &b);
    T_EQ_U(b.task_id, 9u);
    T_EQ_U(b.timeout_ms, 30000u);
    T_EQ_STR(b.command, "df -h /");
}

static void test_msg_exec_result_roundtrip(void)
{
    struct my_exec_result a = {.task_id = 9,
                               .exit_code = 3,
                               .flags = MY_EXEC_TRUNCATED,
                               .duration_ms = 42,
                               .out = (const uint8_t *)"out\n",
                               .out_len = 4},
                          b;
    struct my_buf buf;
    my_buf_init(&buf, MY_MAX_BODY);
    T_EQ_I(my_enc_exec_result(&buf, &a), 0);
    T_EQ_I(my_dec_exec_result(my_buf_ptr(&buf), buf.len, &b), 0);
    T_EQ_U(b.task_id, 9u);
    T_EQ_I(b.exit_code, 3);
    T_EQ_U(b.flags, MY_EXEC_TRUNCATED);
    T_EQ_U(b.duration_ms, 42u);
    T_EQ_U(b.out_len, 4u);
    T_EQ_MEM(b.out, "out\n", 4);
    my_buf_free(&buf);
}

static void test_msg_negative_exit_code(void)
{
    struct my_exec_result a = {.task_id = 1, .exit_code = -1}, b;
    ENC_DEC(my_enc_exec_result, my_dec_exec_result, &a, &b);
    T_EQ_I(b.exit_code, -1);
}

static void test_msg_exec_result_output_limit(void)
{
    struct my_buf w;
    struct my_wr wr = {&w, 0};
    struct my_exec_result b;
    uint8_t *big = calloc(1, MY_MAX_OUTPUT + 1);
    my_buf_init(&w, MY_MAX_BODY);
    my_wr_u32(&wr, 1);
    my_wr_u32(&wr, 0);
    my_wr_u8(&wr, 0);
    my_wr_u32(&wr, 0);
    my_wr_bytes(&wr, big, MY_MAX_OUTPUT + 1);
    T_EQ_I(my_dec_exec_result(my_buf_ptr(&w), w.len, &b), -1);
    my_buf_free(&w);
    free(big);
}

static void test_msg_error_roundtrip(void)
{
    struct my_error a = {MY_ERR_NO_HOST, "no such host"}, b;
    ENC_DEC(my_enc_error, my_dec_error, &a, &b);
    T_EQ_U(b.code, MY_ERR_NO_HOST);
    T_EQ_STR(b.msg, "no such host");
    T_EQ_STR(my_err_name(MY_ERR_NO_HOST), "NO_HOST");
    T_EQ_STR(my_err_name(999), "UNKNOWN");
}

static void test_msg_stats_roundtrip(void)
{
    struct my_stats a = {1, 2, 3, 4, 5, 6, 7, 8, 9}, b;
    ENC_DEC(my_enc_stats, my_dec_stats, &a, &b);
    T_EQ_U(b.total_frames, 1u);
    T_EQ_U(b.hellos, 2u);
    T_EQ_U(b.heartbeats, 3u);
    T_EQ_U(b.execs, 4u);
    T_EQ_U(b.active_conns, 5u);
    T_EQ_U(b.hosts_known, 6u);
    T_EQ_U(b.hosts_online, 7u);
    T_EQ_U(b.tasks_queued, 8u);
    T_EQ_U(b.tasks_running, 9u);
}

static void test_msg_ctl_exec_roundtrip(void)
{
    static struct my_ctl_exec a, b;
    memset(&a, 0, sizeof a);
    a.timeout_ms = 1000;
    a.wait = 1;
    a.all = 0;
    a.n_hosts = 3;
    a.host_ids[0] = 1;
    a.host_ids[1] = 2;
    a.host_ids[2] = 5;
    strcpy(a.command, "uname -a");
    ENC_DEC(my_enc_ctl_exec, my_dec_ctl_exec, &a, &b);
    T_EQ_U(b.timeout_ms, 1000u);
    T_EQ_U(b.wait, 1u);
    T_EQ_U(b.all, 0u);
    T_EQ_U(b.n_hosts, 3u);
    T_EQ_U(b.host_ids[2], 5u);
    T_EQ_STR(b.command, "uname -a");
}

static void test_msg_ctl_exec_too_many_hosts(void)
{
    struct my_buf w;
    struct my_wr wr = {&w, 0};
    static struct my_ctl_exec b;
    my_buf_init(&w, MY_MAX_BODY);
    my_wr_u32(&wr, 1000);
    my_wr_u8(&wr, 0);
    my_wr_u8(&wr, 0);
    my_wr_u32(&wr, MY_MAX_HOSTS + 1);
    for (int i = 0; i < MY_MAX_HOSTS + 1; i++)
        my_wr_u32(&wr, (uint32_t)i);
    my_wr_str(&wr, "x");
    T_EQ_I(my_dec_ctl_exec(my_buf_ptr(&w), w.len, &b), -1);
    my_buf_free(&w);
}

static void test_msg_page_req_roundtrip(void)
{
    struct my_page_req a = {1024, 7}, b;
    ENC_DEC(my_enc_page_req, my_dec_page_req, &a, &b);
    T_EQ_U(b.offset, 1024u);
    T_EQ_U(b.filter_host_id, 7u);
}

static void test_msg_host_page_roundtrip(void)
{
    struct my_host_info h[3], g;
    struct my_buf buf;
    struct my_rd r;
    uint32_t total, n;
    memset(h, 0, sizeof h);
    for (int i = 0; i < 3; i++) {
        h[i].host_id = (uint32_t)i + 1;
        h[i].online = (uint8_t)(i & 1);
        snprintf(h[i].machine_id, sizeof h[i].machine_id, "m-%d", i);
        snprintf(h[i].hostname, sizeof h[i].hostname, "host-%d", i);
        strcpy(h[i].os, "Linux");
        strcpy(h[i].ip, "10.0.0.1");
        h[i].m.cpu_pm = 100;
        h[i].connected_wall_ms = 1000;
        h[i].last_seen_wall_ms = 2000;
        h[i].queued = 4;
    }
    my_buf_init(&buf, MY_MAX_BODY);
    T_EQ_I(my_enc_host_page(&buf, 10, h, 3), 0);
    my_rd_init(&r, my_buf_ptr(&buf), buf.len);
    T_EQ_I(my_dec_host_page_hdr(&r, &total, &n), 0);
    T_EQ_U(total, 10u);
    T_EQ_U(n, 3u);
    for (uint32_t i = 0; i < n; i++) {
        T_EQ_I(my_dec_host_info_rd(&r, &g), 0);
        T_EQ_U(g.host_id, i + 1);
        T_EQ_U(g.online, i & 1);
        T_EQ_STR(g.hostname, h[i].hostname);
        T_EQ_STR(g.machine_id, h[i].machine_id);
        T_EQ_STR(g.os, "Linux");
        T_EQ_STR(g.ip, "10.0.0.1");
        T_EQ_U(g.m.cpu_pm, 100u);
        T_EQ_U(g.connected_wall_ms, 1000u);
        T_EQ_U(g.last_seen_wall_ms, 2000u);
        T_EQ_U(g.queued, 4u);
    }
    my_buf_free(&buf);
}

static void test_msg_task_info_roundtrip(void)
{
    static struct my_task_info a, b;
    memset(&a, 0, sizeof a);
    a.task_id = 11;
    a.host_id = 2;
    strcpy(a.hostname, "host-2");
    a.state = MY_TASK_FAILED;
    a.fail_code = MY_ERR_DISCONNECTED;
    a.exit_code = -1;
    a.flags = MY_EXEC_TIMED_OUT;
    a.created_wall_ms = 5;
    a.finished_wall_ms = 6;
    a.duration_ms = 7;
    strcpy(a.command, "sleep 9");
    a.out = (const uint8_t *)"zz";
    a.out_len = 2;
    ENC_DEC(my_enc_task_info, my_dec_task_info, &a, &b);
    T_EQ_U(b.task_id, 11u);
    T_EQ_U(b.host_id, 2u);
    T_EQ_STR(b.hostname, "host-2");
    T_EQ_U(b.state, MY_TASK_FAILED);
    T_EQ_U(b.fail_code, MY_ERR_DISCONNECTED);
    T_EQ_I(b.exit_code, -1);
    T_EQ_U(b.flags, MY_EXEC_TIMED_OUT);
    T_EQ_U(b.created_wall_ms, 5u);
    T_EQ_U(b.finished_wall_ms, 6u);
    T_EQ_U(b.duration_ms, 7u);
    T_EQ_STR(b.command, "sleep 9");
    T_EQ_U(b.out_len, 2u);
    T_EQ_STR(my_task_state_name(MY_TASK_FAILED), "FAILED");
}

static void test_msg_task_list_roundtrip(void)
{
    static struct my_task_info t[2], g;
    struct my_buf buf;
    struct my_rd r;
    uint32_t total, n;
    memset(t, 0, sizeof t);
    t[0].task_id = 1;
    t[1].task_id = 2;
    strcpy(t[1].command, "echo hi");
    my_buf_init(&buf, MY_MAX_BODY);
    T_EQ_I(my_enc_task_list(&buf, 5, t, 2), 0);
    my_rd_init(&r, my_buf_ptr(&buf), buf.len);
    T_EQ_I(my_dec_task_list_hdr(&r, &total, &n), 0);
    T_EQ_U(total, 5u);
    T_EQ_U(n, 2u);
    T_EQ_I(my_dec_task_info_rd(&r, &g), 0);
    T_EQ_U(g.task_id, 1u);
    T_EQ_I(my_dec_task_info_rd(&r, &g), 0);
    T_EQ_STR(g.command, "echo hi");
    my_buf_free(&buf);
}

static void test_msg_truncated_body_rejected(void)
{
    struct my_hello_ack b;
    const uint8_t wire[6] = {0, 0, 0, 1, 0, 0};
    T_EQ_I(my_dec_hello_ack(wire, sizeof wire, &b), -1);
}

static void test_file_messages(void)
{
    uint8_t data[] = {0, 255, 3};
    struct my_file_upload a = {.host_id = 2,
                               .transfer_id = 99,
                               .action = MY_FILE_CHUNK,
                               .size = UINT64_MAX,
                               .offset = 1234,
                               .crc32 = 5678,
                               .mode = 0755,
                               .path = "/tmp/file",
                               .data = data,
                               .data_len = sizeof data},
                          b;
    struct my_buf buf;
    my_buf_init(&buf, MY_MAX_BODY);
    T_EQ_I(my_enc_file_upload(&buf, &a), 0);
    T_EQ_I(my_dec_file_upload(my_buf_ptr(&buf), buf.len, &b), 0);
    T_EQ_U(b.host_id, a.host_id);
    T_EQ_U(b.transfer_id, a.transfer_id);
    T_EQ_U(b.action, a.action);
    T_EQ_U(b.size, a.size);
    T_EQ_U(b.offset, a.offset);
    T_EQ_U(b.crc32, a.crc32);
    T_EQ_U(b.mode, a.mode);
    T_EQ_STR(b.path, a.path);
    T_EQ_U(b.data_len, sizeof data);
    T_EQ_MEM(b.data, data, sizeof data);
    for (size_t n = 0; n < buf.len; n++)
        T_EQ_I(my_dec_file_upload(my_buf_ptr(&buf), n, &b), -1);
    /* Both direct and IPC opcodes preserve their bodies in frame round trips. */
    uint16_t ops[] = {MY_OP_FILE_UPLOAD, MY_OP_ROUTE_UPLOAD, MY_OP_FILE_UPLOAD_RESULT,
                      MY_OP_ROUTE_UPLOAD_RESULT};
    for (size_t k = 0; k < sizeof ops / sizeof ops[0]; k++) {
        struct my_buf frame, body;
        my_buf_init(&frame, MY_MAX_BODY);
        my_buf_init(&body, MY_MAX_BODY);
        struct my_wr w = {&body, 0};
        if (k == 1 || k == 3)
            my_wr_u32(&w, 7);
        if (k < 2)
            T_EQ_I(my_enc_file_upload(&body, &a), 0);
        else {
            struct my_file_result result = {2, 99, MY_ERR_BAD_REQUEST}, decoded;
            T_EQ_I(my_enc_file_result(&body, &result), 0);
            size_t skip = k == 3 ? 4 : 0;
            T_EQ_I(my_dec_file_result(my_buf_ptr(&body) + skip, body.len - skip, &decoded), 0);
            T_EQ_U(decoded.host_id, 2);
            T_EQ_U(decoded.transfer_id, 99);
            T_EQ_U(decoded.code, MY_ERR_BAD_REQUEST);
            for (size_t n = 0; n < body.len - skip; n++)
                T_EQ_I(my_dec_file_result(my_buf_ptr(&body) + skip, n, &decoded), -1);
        }
        T_EQ_I(my_frame_encode(&frame, ops[k], 0, 42, my_buf_ptr(&body), body.len), 0);
        struct my_hdr h;
        const uint8_t *p;
        size_t len;
        T_EQ_I(my_frame_parse(my_buf_ptr(&frame), frame.len, &h, &p, &len), MY_PARSE_OK);
        T_EQ_U(h.opcode, ops[k]);
        T_EQ_MEM(p, my_buf_ptr(&body), body.len);
        my_buf_free(&body);
        my_buf_free(&frame);
    }
    a.data_len = MY_FILE_CHUNK_MAX + 1;
    T_EQ_I(my_enc_file_upload(&buf, &a), -1);
    my_buf_free(&buf);
}

static void test_msg_tag_validation(void)
{
    T_ASSERT(my_tag_valid("lab"));
    T_ASSERT(my_tag_valid("floor-2.room_A"));
    T_ASSERT(!my_tag_valid(""));
    T_ASSERT(!my_tag_valid("has space"));
    T_ASSERT(!my_tag_valid("tab\t"));
    T_ASSERT(!my_tag_valid("abcdefghijklmnopqrstuvwx")); /* 24 chars: one too many */
    T_ASSERT(my_tag_valid("abcdefghijklmnopqrstuvw"));
}

static void test_msg_ctl_tag_roundtrip(void)
{
    struct my_ctl_tag a = {.action = MY_TAG_DEL, .host_id = 42}, b;
    strcpy(a.tag, "lab");
    ENC_DEC(my_enc_ctl_tag, my_dec_ctl_tag, &a, &b);
    T_EQ_U(b.action, MY_TAG_DEL);
    T_EQ_U(b.host_id, 42u);
    T_EQ_STR(b.tag, "lab");
}

static void test_msg_ctl_tag_rejects_bad_input(void)
{
    struct my_ctl_tag a = {.action = 9, .host_id = 1}, b;
    struct my_buf buf;
    strcpy(a.tag, "lab");
    my_buf_init(&buf, MY_MAX_BODY);
    T_EQ_I(my_enc_ctl_tag(&buf, &a), 0);
    T_EQ_I(my_dec_ctl_tag(my_buf_ptr(&buf), buf.len, &b), -1); /* unknown action */
    my_buf_clear(&buf);
    a.action = MY_TAG_ADD;
    strcpy(a.tag, "bad tag");
    T_EQ_I(my_enc_ctl_tag(&buf, &a), 0);
    T_EQ_I(my_dec_ctl_tag(my_buf_ptr(&buf), buf.len, &b), -1); /* invalid characters */
    my_buf_free(&buf);
}

static void test_msg_tag_page_roundtrip(void)
{
    struct my_host_tags h[2], g;
    struct my_buf buf;
    struct my_rd r;
    uint32_t total, n;
    memset(h, 0, sizeof h);
    h[0].host_id = 3;
    h[0].n = 2;
    strcpy(h[0].tags[0], "lab");
    strcpy(h[0].tags[1], "linux");
    h[1].host_id = 9;
    my_buf_init(&buf, MY_MAX_BODY);
    T_EQ_I(my_enc_tag_page(&buf, 5, h, 2), 0);
    my_rd_init(&r, my_buf_ptr(&buf), buf.len);
    T_EQ_I(my_dec_tag_page_hdr(&r, &total, &n), 0);
    T_EQ_U(total, 5u);
    T_EQ_U(n, 2u);
    T_EQ_I(my_dec_host_tags_rd(&r, &g), 0);
    T_EQ_U(g.host_id, 3u);
    T_EQ_U(g.n, 2u);
    T_EQ_STR(g.tags[0], "lab");
    T_EQ_STR(g.tags[1], "linux");
    T_EQ_I(my_dec_host_tags_rd(&r, &g), 0);
    T_EQ_U(g.host_id, 9u);
    T_EQ_U(g.n, 0u);
    T_ASSERT(r.off == r.len);
    my_buf_free(&buf);
}

static void test_msg_host_tags_too_many_rejected(void)
{
    struct my_buf buf;
    struct my_wr w;
    struct my_rd r;
    struct my_host_tags g;
    my_buf_init(&buf, MY_MAX_BODY);
    w = (struct my_wr){&buf, 0};
    my_wr_u32(&w, 1);
    my_wr_u8(&w, MY_TAGS_PER_HOST + 1);
    for (int i = 0; i <= MY_TAGS_PER_HOST; i++)
        my_wr_str(&w, "t");
    my_rd_init(&r, my_buf_ptr(&buf), buf.len);
    T_EQ_I(my_dec_host_tags_rd(&r, &g), -1);
    my_buf_free(&buf);
}

static void test_msg_alert_list_roundtrip(void)
{
    struct my_alert_info a = {.alert_id = 7,
                              .host_id = 2,
                              .kind = MY_ALERT_DISK,
                              .state = MY_ALERT_FIRING,
                              .value_pm = 951,
                              .threshold_pm = 900,
                              .for_ms = 30000,
                              .started_wall_ms = 1000,
                              .changed_wall_ms = 31000},
                         b;
    struct my_buf buf;
    struct my_rd r;
    uint32_t total, n;
    strcpy(a.hostname, "pc-01");
    my_buf_init(&buf, MY_MAX_BODY);
    T_EQ_I(my_enc_alert_list(&buf, 1, &a, 1), 0);
    my_rd_init(&r, my_buf_ptr(&buf), buf.len);
    T_EQ_I(my_dec_alert_list_hdr(&r, &total, &n), 0);
    T_EQ_U(n, 1u);
    T_EQ_I(my_dec_alert_info_rd(&r, &b), 0);
    T_EQ_U(b.alert_id, 7u);
    T_EQ_U(b.host_id, 2u);
    T_EQ_STR(b.hostname, "pc-01");
    T_EQ_U(b.kind, MY_ALERT_DISK);
    T_EQ_U(b.state, MY_ALERT_FIRING);
    T_EQ_U(b.value_pm, 951u);
    T_EQ_U(b.threshold_pm, 900u);
    T_EQ_U(b.for_ms, 30000u);
    T_EQ_U(b.started_wall_ms, 1000u);
    T_EQ_U(b.changed_wall_ms, 31000u);
    T_EQ_STR(my_alert_kind_name(MY_ALERT_DISK), "disk");
    T_EQ_STR(my_alert_state_name(MY_ALERT_RESOLVED), "RESOLVED");
    my_buf_free(&buf);
}

int main(void)
{
    T_RUN(test_file_messages);
    T_RUN(test_msg_hello_roundtrip);
    T_RUN(test_msg_hello_long_field_rejected);
    T_RUN(test_msg_hello_ack_roundtrip);
    T_RUN(test_msg_metrics_roundtrip);
    T_RUN(test_msg_exec_roundtrip);
    T_RUN(test_msg_exec_result_roundtrip);
    T_RUN(test_msg_negative_exit_code);
    T_RUN(test_msg_exec_result_output_limit);
    T_RUN(test_msg_error_roundtrip);
    T_RUN(test_msg_stats_roundtrip);
    T_RUN(test_msg_ctl_exec_roundtrip);
    T_RUN(test_msg_ctl_exec_too_many_hosts);
    T_RUN(test_msg_page_req_roundtrip);
    T_RUN(test_msg_host_page_roundtrip);
    T_RUN(test_msg_task_info_roundtrip);
    T_RUN(test_msg_task_list_roundtrip);
    T_RUN(test_msg_truncated_body_rejected);
    T_RUN(test_msg_tag_validation);
    T_RUN(test_msg_ctl_tag_roundtrip);
    T_RUN(test_msg_ctl_tag_rejects_bad_input);
    T_RUN(test_msg_tag_page_roundtrip);
    T_RUN(test_msg_host_tags_too_many_rejected);
    T_RUN(test_msg_alert_list_roundtrip);
    T_DONE();
}
