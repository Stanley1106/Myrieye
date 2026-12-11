#include "../server/conn.h"
#include "../server/ipc.h"

#include <errno.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#include "myrieye/net.h"
#include "t.h"

static int frames;
static uint32_t last_req;

static int count_frame(struct conn *c, const struct my_hdr *h, const uint8_t *body, void *ctx)
{
    (void)c;
    (void)body;
    (void)ctx;
    frames++;
    if (h->req_id != last_req + 1)
        return -1; /* out of order */
    last_req = h->req_id;
    return 0;
}

static void three_frames(struct my_buf *f)
{
    my_buf_init(f, 4096);
    for (uint32_t i = 1; i <= 3; i++)
        my_frame_encode(f, MY_OP_HEARTBEAT, 0, i, "abcd", 4);
}

static void pair(int sv[2])
{
    socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    my_set_nonblock(sv[1]);
}

static void test_conn_fragmented(void)
{
    int sv[2], why = 0;
    struct conn c;
    struct my_buf f;
    pair(sv);
    conn_init(&c, sv[1], 1);
    three_frames(&f);
    frames = 0;
    last_req = 0;
    for (size_t i = 0; i < f.len; i++) {
        T_EQ_I(write(sv[0], my_buf_ptr(&f) + i, 1), 1);
        T_EQ_I(conn_on_readable(&c, count_frame, NULL, &why), 0);
    }
    T_EQ_I(frames, 3);
    my_buf_free(&f);
    conn_free(&c);
    close(sv[0]);
}

static void test_conn_coalesced(void)
{
    int sv[2], why = 0;
    struct conn c;
    struct my_buf f;
    pair(sv);
    conn_init(&c, sv[1], 1);
    three_frames(&f);
    frames = 0;
    last_req = 0;
    T_EQ_I(write(sv[0], my_buf_ptr(&f), f.len), (int)f.len);
    T_EQ_I(conn_on_readable(&c, count_frame, NULL, &why), 0);
    T_EQ_I(frames, 3);
    my_buf_free(&f);
    conn_free(&c);
    close(sv[0]);
}

static void test_conn_bad_frame_closes(void)
{
    int sv[2], why = 0;
    struct conn c;
    pair(sv);
    conn_init(&c, sv[1], 1);
    T_EQ_I(write(sv[0], "GARBAGE-GARBAGE-GARBAGE", 23), 23);
    T_EQ_I(conn_on_readable(&c, count_frame, NULL, &why), -1);
    T_EQ_I(why, MY_PARSE_BAD_MAGIC);
    conn_free(&c);
    close(sv[0]);
}

static void test_conn_eof(void)
{
    int sv[2], why = 7;
    struct conn c;
    pair(sv);
    conn_init(&c, sv[1], 1);
    close(sv[0]);
    T_EQ_I(conn_on_readable(&c, count_frame, NULL, &why), -1);
    T_EQ_I(why, 0);
    conn_free(&c);
}

static void test_conn_handler_close(void)
{
    int sv[2], why = 0;
    struct conn c;
    struct my_buf f;
    pair(sv);
    conn_init(&c, sv[1], 1);
    my_buf_init(&f, 256);
    my_frame_encode(&f, MY_OP_HEARTBEAT, 0, 5, NULL, 0); /* req 5 is out of order */
    T_EQ_I(write(sv[0], my_buf_ptr(&f), f.len), (int)f.len);
    frames = 0;
    last_req = 0;
    T_EQ_I(conn_on_readable(&c, count_frame, NULL, &why), -1);
    T_EQ_I(why, CONN_CLOSED_BY_HANDLER);
    my_buf_free(&f);
    conn_free(&c);
    close(sv[0]);
}

static void test_conn_flush_partial(void)
{
    int sv[2], small = 4096;
    struct conn c;
    struct my_buf body, got;
    const size_t total = 2u << 20;
    socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &small, sizeof small);
    my_set_nonblock(sv[0]);
    conn_init(&c, sv[0], 1);
    my_buf_init(&body, MY_MAX_BODY);
    uint8_t *p = my_buf_reserve(&body, 1000);
    for (int i = 0; i < 1000; i++)
        p[i] = (uint8_t)i;
    my_buf_commit(&body, 1000);
    size_t queued = 0;
    while (queued < total) {
        T_EQ_I(conn_queue(&c, MY_OP_HEARTBEAT_ACK, 1, NULL), 0);
        T_EQ_I(conn_queue(&c, MY_OP_EXEC_RESULT, 2, &body), 0);
        queued += 20 + 20 + 1000;
    }
    T_EQ_I(conn_flush(&c), 0); /* socket buffer is far smaller than 2 MiB */
    T_ASSERT(!conn_wants_read(&c) || c.tx.len > 0);
    my_buf_init(&got, 4u << 20);
    char tmp[65536];
    for (int spins = 0; spins < 100000; spins++) {
        ssize_t n = recv(sv[1], tmp, sizeof tmp, MSG_DONTWAIT);
        if (n > 0)
            my_buf_append(&got, tmp, (size_t)n);
        int rc = conn_flush(&c);
        T_ASSERT(rc >= 0);
        if (rc == 1 && n <= 0)
            break;
    }
    T_EQ_U(got.len, queued);
    /* spot-check the stream is intact: every frame parses */
    size_t off = 0, nframes = 0;
    while (off < got.len) {
        struct my_hdr h;
        const uint8_t *b;
        size_t fl;
        if (my_frame_parse(my_buf_ptr(&got) + off, got.len - off, &h, &b, &fl) != MY_PARSE_OK)
            T_FAIL("frame at %zu does not parse", off);
        off += fl;
        nframes++;
    }
    T_EQ_U(nframes * 520, queued);
    my_buf_free(&body);
    my_buf_free(&got);
    conn_free(&c);
    close(sv[1]);
}

static void test_ipc_roundtrip(void)
{
    int sv[2];
    struct my_buf body, scratch;
    struct my_hdr h;
    const uint8_t *b;
    T_EQ_I(ipc_pair(sv), 0);
    my_buf_init(&body, 64);
    my_buf_append(&body, "xyz", 3);
    T_EQ_I(ipc_send(sv[0], MY_OP_ROUTE_HOST_UP, 1, &body), 0);
    T_EQ_I(ipc_send(sv[0], MY_OP_SHUTDOWN, 2, NULL), 0);
    my_buf_init(&scratch, MY_HDR_LEN + MY_MAX_BODY);
    T_EQ_I(ipc_recv(sv[1], &scratch, &h, &b), 1);
    T_EQ_U(h.opcode, MY_OP_ROUTE_HOST_UP);
    T_EQ_U(h.body_len, 3u);
    T_EQ_MEM(b, "xyz", 3);
    T_EQ_I(ipc_recv(sv[1], &scratch, &h, &b), 1);
    T_EQ_U(h.opcode, MY_OP_SHUTDOWN);
    T_EQ_U(h.req_id, 2u);
    my_buf_free(&body);
    my_buf_free(&scratch);
    close(sv[0]);
    close(sv[1]);
}

static void test_ipc_max_route_message(void)
{
    int sv[2];
    struct my_buf body, scratch;
    struct my_hdr h;
    const uint8_t *b;
    T_EQ_I(ipc_pair(sv), 0);
    my_buf_init(&body, 70000);
    memset(my_buf_reserve(&body, 65700), 'x', 65700);
    my_buf_commit(&body, 65700);
    T_EQ_I(ipc_send(sv[0], MY_OP_ROUTE_EXEC_RESULT, 9, &body), 0);
    my_buf_init(&scratch, MY_HDR_LEN + MY_MAX_BODY);
    T_EQ_I(ipc_recv(sv[1], &scratch, &h, &b), 1);
    T_EQ_U(h.body_len, 65700u);
    my_buf_free(&body);
    my_buf_free(&scratch);
    close(sv[0]);
    close(sv[1]);
}

static void test_ipc_eof(void)
{
    int sv[2];
    struct my_buf scratch;
    struct my_hdr h;
    const uint8_t *b;
    T_EQ_I(ipc_pair(sv), 0);
    close(sv[0]);
    my_buf_init(&scratch, MY_HDR_LEN + MY_MAX_BODY);
    T_EQ_I(ipc_recv(sv[1], &scratch, &h, &b), 0);
    my_buf_free(&scratch);
    close(sv[1]);
}

static void test_ipc_rejects_garbage(void)
{
    int sv[2];
    struct my_buf scratch;
    struct my_hdr h;
    const uint8_t *b;
    T_EQ_I(ipc_pair(sv), 0);
    T_EQ_I(send(sv[0], "not a frame at all!!!", 21, 0), 21);
    my_buf_init(&scratch, MY_HDR_LEN + MY_MAX_BODY);
    T_EQ_I(ipc_recv(sv[1], &scratch, &h, &b), -1);
    my_buf_free(&scratch);
    close(sv[0]);
    close(sv[1]);
}

int main(void)
{
    T_RUN(test_conn_fragmented);
    T_RUN(test_conn_coalesced);
    T_RUN(test_conn_bad_frame_closes);
    T_RUN(test_conn_eof);
    T_RUN(test_conn_handler_close);
    T_RUN(test_conn_flush_partial);
    T_RUN(test_ipc_roundtrip);
    T_RUN(test_ipc_max_route_message);
    T_RUN(test_ipc_eof);
    T_RUN(test_ipc_rejects_garbage);
    T_DONE();
}
