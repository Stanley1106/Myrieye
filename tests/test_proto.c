#include "myrieye/proto.h"

#include "t.h"

static void test_op_names(void)
{
    T_EQ_STR(my_op_name(MY_OP_EXEC_RESULT), "EXEC_RESULT");
    T_EQ_STR(my_op_name(MY_OP_HELLO), "HELLO");
    T_EQ_STR(my_op_name(0x1234), "UNKNOWN");
    T_EQ_U(my_op_max_body(MY_OP_HEARTBEAT), 64u);
    T_EQ_U(my_op_max_body(0x1234), MY_MAX_BODY);
}

static size_t make_hello(struct my_buf *b)
{
    my_buf_init(b, 4096);
    if (my_frame_encode(b, MY_OP_HELLO, 0, 42, "abc", 3) != 0)
        return 0;
    return b->len;
}

static void test_frame_roundtrip(void)
{
    struct my_buf b;
    struct my_hdr h;
    const uint8_t *body = NULL;
    size_t flen = 0;
    T_EQ_U(make_hello(&b), 23u);
    T_EQ_I(my_frame_parse(my_buf_ptr(&b), b.len, &h, &body, &flen), MY_PARSE_OK);
    T_EQ_U(h.opcode, MY_OP_HELLO);
    T_EQ_U(h.flags, 0u);
    T_EQ_U(h.req_id, 42u);
    T_EQ_U(h.body_len, 3u);
    T_EQ_U(flen, 23u);
    T_EQ_MEM(body, "abc", 3);
    my_buf_free(&b);
}

static void test_frame_need_more(void)
{
    struct my_buf b;
    struct my_hdr h;
    const uint8_t *body;
    size_t flen;
    make_hello(&b);
    for (size_t n = 0; n < 23; n++)
        if (my_frame_parse(my_buf_ptr(&b), n, &h, &body, &flen) != MY_PARSE_NEED_MORE)
            T_FAIL("prefix %zu did not return NEED_MORE", n);
    my_buf_free(&b);
}

static int parse_mutated(size_t idx, uint8_t xor_mask, size_t len)
{
    struct my_buf b;
    struct my_hdr h;
    const uint8_t *body;
    size_t flen;
    make_hello(&b);
    my_buf_ptr(&b)[idx] ^= xor_mask;
    int rc = my_frame_parse(my_buf_ptr(&b), len, &h, &body, &flen);
    my_buf_free(&b);
    return rc;
}

static void test_frame_bad_magic(void)
{
    T_EQ_I(parse_mutated(0, 0xFF, 20), MY_PARSE_BAD_MAGIC);
}

static void test_frame_bad_version(void)
{
    T_EQ_I(parse_mutated(2, 0x02, 20), MY_PARSE_BAD_VERSION);
}

static void test_frame_bad_reserved(void)
{
    T_EQ_I(parse_mutated(7, 0x01, 20), MY_PARSE_BAD_RESERVED);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void test_frame_too_large(void)
{
    struct my_buf b;
    struct my_hdr h;
    const uint8_t *body;
    size_t flen;
    my_buf_init(&b, 4096);
    T_ASSERT(my_frame_encode(&b, MY_OP_HEARTBEAT, 0, 1, NULL, 0) == 0);
    put32(my_buf_ptr(&b) + 12, 65);
    T_EQ_I(my_frame_parse(my_buf_ptr(&b), 20, &h, &body, &flen), MY_PARSE_TOO_LARGE);
    my_buf_clear(&b);
    T_ASSERT(my_frame_encode(&b, 0x1234, 0, 1, NULL, 0) == 0);
    put32(my_buf_ptr(&b) + 12, MY_MAX_BODY + 1);
    T_EQ_I(my_frame_parse(my_buf_ptr(&b), 20, &h, &body, &flen), MY_PARSE_TOO_LARGE);
    my_buf_free(&b);
}

static void test_frame_encode_rejects_oversize(void)
{
    struct my_buf b;
    uint8_t big[65] = {0};
    my_buf_init(&b, 4096);
    T_EQ_I(my_frame_encode(&b, MY_OP_HEARTBEAT, 0, 1, big, sizeof big), -1);
    T_EQ_U(b.len, 0u);
    my_buf_free(&b);
}

static void test_frame_bad_crc(void)
{
    T_EQ_I(parse_mutated(21, 0x01, 23), MY_PARSE_BAD_CRC);
}

static void test_frame_wire_bytes(void)
{
    static const uint8_t want[16] = {0x4D, 0x59, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00,
                                     0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00};
    struct my_buf b;
    my_buf_init(&b, 4096);
    T_ASSERT(my_frame_encode(&b, MY_OP_HELLO, 0, 1, NULL, 0) == 0);
    T_EQ_U(b.len, 20u);
    T_EQ_MEM(my_buf_ptr(&b), want, 16);
    my_buf_free(&b);
}

static void test_parse_strerror(void)
{
    T_EQ_STR(my_parse_strerror(MY_PARSE_BAD_CRC), "bad crc");
    T_EQ_STR(my_parse_strerror(99), "unknown");
}

int main(void)
{
    T_RUN(test_op_names);
    T_RUN(test_frame_roundtrip);
    T_RUN(test_frame_need_more);
    T_RUN(test_frame_bad_magic);
    T_RUN(test_frame_bad_version);
    T_RUN(test_frame_bad_reserved);
    T_RUN(test_frame_too_large);
    T_RUN(test_frame_encode_rejects_oversize);
    T_RUN(test_frame_bad_crc);
    T_RUN(test_frame_wire_bytes);
    T_RUN(test_parse_strerror);
    T_DONE();
}
