#include "myrieye/dispatch.h"
#include "myrieye/net.h"
#include "myrieye/proto.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "t.h"

static void test_send_recv_frame(void)
{
    int sv[2];
    struct my_buf body, scratch;
    struct my_hdr h;
    const uint8_t *p = NULL;
    T_EQ_I(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
    my_buf_init(&body, 64);
    my_buf_append(&body, "ping", 4);
    T_EQ_I(my_send_frame(sv[0], MY_OP_HEARTBEAT, 77, &body), 0);
    T_EQ_I(my_send_frame(sv[0], MY_OP_HEARTBEAT_ACK, 78, NULL), 0);
    my_buf_init(&scratch, MY_HDR_LEN + MY_MAX_BODY);
    T_EQ_I(my_recv_frame(sv[1], &scratch, &h, &p), 1);
    T_EQ_U(h.opcode, MY_OP_HEARTBEAT);
    T_EQ_U(h.req_id, 77u);
    T_EQ_U(h.body_len, 4u);
    T_EQ_MEM(p, "ping", 4);
    T_EQ_I(my_recv_frame(sv[1], &scratch, &h, &p), 1);
    T_EQ_U(h.opcode, MY_OP_HEARTBEAT_ACK);
    T_EQ_U(h.body_len, 0u);
    my_buf_free(&body);
    my_buf_free(&scratch);
    close(sv[0]);
    close(sv[1]);
}

static void test_recv_frame_eof(void)
{
    int sv[2];
    struct my_buf scratch;
    struct my_hdr h;
    const uint8_t *p;
    T_EQ_I(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
    close(sv[0]);
    my_buf_init(&scratch, 1024);
    T_EQ_I(my_recv_frame(sv[1], &scratch, &h, &p), 0);
    my_buf_free(&scratch);
    close(sv[1]);
}

static void test_recv_frame_short_eof(void)
{
    int sv[2];
    struct my_buf scratch;
    struct my_hdr h;
    const uint8_t *p;
    T_EQ_I(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
    T_EQ_I(write(sv[0], "\x4D\x59\x01", 3), 3);
    close(sv[0]);
    my_buf_init(&scratch, 1024);
    T_EQ_I(my_recv_frame(sv[1], &scratch, &h, &p), -1);
    my_buf_free(&scratch);
    close(sv[1]);
}

static void test_recv_frame_bad_crc(void)
{
    int sv[2];
    struct my_buf f, scratch;
    struct my_hdr h;
    const uint8_t *p;
    T_EQ_I(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
    my_buf_init(&f, 64);
    my_frame_encode(&f, MY_OP_HEARTBEAT, 0, 1, "abcd", 4);
    my_buf_ptr(&f)[21] ^= 1;
    T_EQ_I(my_write_full(sv[0], my_buf_ptr(&f), f.len), 0);
    my_buf_init(&scratch, 1024);
    T_EQ_I(my_recv_frame(sv[1], &scratch, &h, &p), MY_PARSE_BAD_CRC - 100);
    my_buf_free(&f);
    my_buf_free(&scratch);
    close(sv[0]);
    close(sv[1]);
}

static void test_tcp_listen_connect(void)
{
    struct sockaddr_in a;
    socklen_t alen = sizeof a;
    struct my_buf scratch;
    struct my_hdr h;
    const uint8_t *p;
    int lfd = my_tcp_listen("127.0.0.1", 0, 16);
    T_ASSERT(lfd >= 0);
    T_ASSERT(fcntl(lfd, F_GETFL) & O_NONBLOCK);
    T_EQ_I(getsockname(lfd, (struct sockaddr *)&a, &alen), 0);
    int cfd = my_tcp_connect("127.0.0.1", ntohs(a.sin_port), 1000);
    T_ASSERT(cfd >= 0);
    T_ASSERT(!(fcntl(cfd, F_GETFL) & O_NONBLOCK));
    int afd = -1;
    for (int i = 0; i < 100 && afd < 0; i++) {
        afd = accept(lfd, NULL, NULL);
        if (afd < 0)
            usleep(1000);
    }
    T_ASSERT(afd >= 0);
    char ip[46];
    T_EQ_I(my_peer_ip(afd, ip), 0);
    T_EQ_STR(ip, "127.0.0.1");
    T_EQ_I(my_send_frame(cfd, MY_OP_HELLO, 5, NULL), 0);
    my_buf_init(&scratch, 1024);
    T_EQ_I(my_recv_frame(afd, &scratch, &h, &p), 1);
    T_EQ_U(h.opcode, MY_OP_HELLO);
    T_EQ_U(h.req_id, 5u);
    my_buf_free(&scratch);
    close(afd);
    close(cfd);
    close(lfd);
}

static void test_tcp_connect_refused(void)
{
    struct sockaddr_in a;
    socklen_t alen = sizeof a;
    int lfd = my_tcp_listen("127.0.0.1", 0, 1);
    T_ASSERT(lfd >= 0);
    getsockname(lfd, (struct sockaddr *)&a, &alen);
    close(lfd);
    T_EQ_I(my_tcp_connect("127.0.0.1", ntohs(a.sin_port), 500), -1);
}

static void test_unix_listen_mode(void)
{
    char path[108];
    struct stat st;
    snprintf(path, sizeof path, "/tmp/myrieye-test-%d.sock", (int)getpid());
    FILE *f = fopen(path, "w");
    T_ASSERT(f != NULL);
    fclose(f);
    int lfd = my_unix_listen(path, 0600, 8);
    T_ASSERT(lfd >= 0);
    T_EQ_I(stat(path, &st), 0);
    T_ASSERT(S_ISSOCK(st.st_mode));
    T_EQ_U(st.st_mode & 0777, 0600u);
    int cfd = my_unix_connect(path);
    T_ASSERT(cfd >= 0);
    close(cfd);
    close(lfd);
    unlink(path);
}

static int seen;
static int on_a(void *ctx, const struct my_hdr *h, const uint8_t *b)
{
    (void)ctx;
    (void)h;
    (void)b;
    seen = 1;
    return 0;
}

static void test_handler_find(void)
{
    static const struct my_handler tbl[] = {{MY_OP_HELLO, on_a}, {MY_OP_HEARTBEAT, on_a}};
    const struct my_handler *hd = my_handler_find(tbl, 2, MY_OP_HEARTBEAT);
    T_ASSERT(hd != NULL);
    T_EQ_I(hd->fn(NULL, NULL, NULL), 0);
    T_EQ_I(seen, 1);
    T_ASSERT(my_handler_find(tbl, 2, MY_OP_EXEC) == NULL);
}

static void test_constant_time_eq(void)
{
    T_EQ_I(my_constant_time_eq("secret", "secret"), 1);
    T_EQ_I(my_constant_time_eq("secret", "secreT"), 0);
    T_EQ_I(my_constant_time_eq("secret", "secrets"), 0);
    T_EQ_I(my_constant_time_eq("", ""), 1);
}

int main(void)
{
    T_RUN(test_send_recv_frame);
    T_RUN(test_recv_frame_eof);
    T_RUN(test_recv_frame_short_eof);
    T_RUN(test_recv_frame_bad_crc);
    T_RUN(test_tcp_listen_connect);
    T_RUN(test_tcp_connect_refused);
    T_RUN(test_unix_listen_mode);
    T_RUN(test_handler_find);
    T_RUN(test_constant_time_eq);
    T_DONE();
}
