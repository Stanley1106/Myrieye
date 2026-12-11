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

static void test_wr_rd_roundtrip(void)
{
    struct my_buf b;
    struct my_wr w;
    struct my_rd r;
    char str[16];
    uint32_t n = 0;
    my_buf_init(&b, 4096);
    w.b = &b;
    w.err = 0;
    my_wr_u8(&w, 0xAB);
    my_wr_u16(&w, 0xBEEF);
    my_wr_u32(&w, 0xDEADBEEFu);
    my_wr_u64(&w, 0x0123456789ABCDEFull);
    my_wr_str(&w, "hello");
    my_wr_bytes(&w, "\x00\x01\x02", 3);
    T_EQ_I(w.err, 0);
    T_EQ_U(b.len, 1u + 2 + 4 + 8 + 2 + 5 + 4 + 3);
    T_EQ_MEM(my_buf_ptr(&b) + 1, "\xBE\xEF", 2);
    my_rd_init(&r, my_buf_ptr(&b), b.len);
    T_EQ_U(my_rd_u8(&r), 0xABu);
    T_EQ_U(my_rd_u16(&r), 0xBEEFu);
    T_EQ_U(my_rd_u32(&r), 0xDEADBEEFu);
    T_EQ_U(my_rd_u64(&r), 0x0123456789ABCDEFull);
    my_rd_str(&r, str, sizeof str);
    T_EQ_STR(str, "hello");
    const uint8_t *p = my_rd_bytes(&r, &n, 16);
    T_ASSERT(p != NULL);
    T_EQ_U(n, 3u);
    T_EQ_MEM(p, "\x00\x01\x02", 3);
    T_ASSERT(my_rd_ok(&r));
    my_buf_free(&b);
}

static void test_rd_underrun(void)
{
    struct my_rd r;
    const uint8_t two[2] = {1, 2};
    my_rd_init(&r, two, sizeof two);
    T_EQ_U(my_rd_u32(&r), 0u);
    T_ASSERT(!my_rd_ok(&r));
    T_EQ_U(my_rd_u8(&r), 0u); /* sticky */
}

static void test_rd_str_too_long(void)
{
    struct my_buf b;
    struct my_wr w = {&b, 0};
    struct my_rd r;
    char dst[8];
    my_buf_init(&b, 64);
    my_wr_str(&w, "0123456789");
    my_rd_init(&r, my_buf_ptr(&b), b.len);
    my_rd_str(&r, dst, sizeof dst);
    T_ASSERT(!my_rd_ok(&r));
    T_EQ_STR(dst, "");
    my_buf_free(&b);
}

static void test_rd_str_embedded_nul(void)
{
    const uint8_t wire[] = {0x00, 0x03, 'a', 0x00, 'b'};
    struct my_rd r;
    char dst[8];
    my_rd_init(&r, wire, sizeof wire);
    my_rd_str(&r, dst, sizeof dst);
    T_ASSERT(!my_rd_ok(&r));
}

static void test_rd_bytes_over_max(void)
{
    const uint8_t wire[] = {0x00, 0x00, 0x00, 0x05, 1, 2, 3, 4, 5};
    struct my_rd r;
    uint32_t n;
    my_rd_init(&r, wire, sizeof wire);
    T_ASSERT(my_rd_bytes(&r, &n, 4) == NULL);
    T_ASSERT(!my_rd_ok(&r));
}

static void test_wr_str_too_long(void)
{
    static char big[70000];
    struct my_buf b;
    struct my_wr w = {&b, 0};
    memset(big, 'a', sizeof big - 1);
    my_buf_init(&b, 1u << 20);
    my_wr_str(&w, big);
    T_ASSERT(w.err != 0);
    my_buf_free(&b);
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
    T_RUN(test_wr_rd_roundtrip);
    T_RUN(test_rd_underrun);
    T_RUN(test_rd_str_too_long);
    T_RUN(test_rd_str_embedded_nul);
    T_RUN(test_rd_bytes_over_max);
    T_RUN(test_wr_str_too_long);
    T_DONE();
}
