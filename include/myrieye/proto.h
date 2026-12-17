#ifndef MYRIEYE_PROTO_H
#define MYRIEYE_PROTO_H

#include <stddef.h>
#include <stdint.h>

#include "myrieye/buf.h"

#define MY_MAGIC 0x4D59u
#define MY_VERSION 1u
#define MY_HDR_LEN 20u
#define MY_MAX_BODY (1u << 20)
#define MY_FLAG_ENCRYPTED 0x01u
#define MY_OP_RESPONSE 0x8000u

/* X(name, value, max_body): the single source of truth for opcodes. */
/* clang-format off */
#define MY_OPCODES(X)                                                    \
    X(HELLO, 0x0001, 512)            X(HELLO_ACK, 0x8001, 16)            \
    X(HEARTBEAT, 0x0002, 64)         X(HEARTBEAT_ACK, 0x8002, 0)         \
    X(EXEC, 0x0003, 4200)            X(EXEC_RESULT, 0x8003, 65600)       \
    X(CTL_HOSTS, 0x0101, 8)          X(CTL_HOSTS_RESP, 0x8101, MY_MAX_BODY) \
    X(CTL_EXEC, 0x0102, 4096*4+4200) X(CTL_EXEC_RESP, 0x8102, MY_MAX_BODY) \
    X(CTL_STATS, 0x0103, 0)          X(CTL_STATS_RESP, 0x8103, 128)      \
    X(CTL_TASKS, 0x0104, 12)         X(CTL_TASKS_RESP, 0x8104, MY_MAX_BODY) \
    X(CTL_TASK, 0x0105, 4)           X(CTL_TASK_RESP, 0x8105, 70000)     \
    X(ROUTE_EXEC, 0x0201, 4300)      X(ROUTE_EXEC_RESULT, 0x0202, 65700) \
    X(ROUTE_HOST_UP, 0x0203, 8)      X(ROUTE_HOST_DOWN, 0x0204, 8)       \
    X(FILE_UPLOAD, 0x0300, 37000)    X(FILE_UPLOAD_RESULT, 0x8300, 32)   \
    X(ROUTE_UPLOAD, 0x0301, 37008)   X(ROUTE_UPLOAD_RESULT, 0x8301, 40) \
    X(FILE_DOWNLOAD, 0x0302, 37000)  X(FILE_DOWNLOAD_RESULT, 0x8302, 37000) \
    X(ROUTE_DOWNLOAD, 0x0303, 37008) X(ROUTE_DOWNLOAD_RESULT, 0x8303, 37008) \
    X(CTL_TAG, 0x0601, 40)           X(CTL_TAG_RESP, 0x8601, 0)          \
    X(CTL_TAGS, 0x0602, 8)           X(CTL_TAGS_RESP, 0x8602, MY_MAX_BODY) \
    X(CTL_ALERTS, 0x0603, 8)         X(CTL_ALERTS_RESP, 0x8603, MY_MAX_BODY) \
    X(SHUTDOWN, 0x0205, 0)           X(ERROR, 0xFFFF, 256)
/* clang-format on */

enum my_opcode {
#define MY_X_ENUM(n, v, m) MY_OP_##n = v,
    MY_OPCODES(MY_X_ENUM)
#undef MY_X_ENUM
};

const char *my_op_name(uint16_t op);  /* "HELLO"; "UNKNOWN" otherwise */
uint32_t my_op_max_body(uint16_t op); /* table value; MY_MAX_BODY for unknown */

struct my_hdr {
    uint16_t opcode;
    uint8_t flags;
    uint32_t req_id;
    uint32_t body_len;
};

/* Appends header + body with crc set. -1/EMSGSIZE if body_len exceeds the opcode's limit.
 * body must not point into out (out may be reallocated). */
int my_frame_encode(struct my_buf *out, uint16_t opcode, uint8_t flags, uint32_t req_id,
                    const void *body, uint32_t body_len);

enum my_parse_rc {
    MY_PARSE_OK = 1,
    MY_PARSE_NEED_MORE = 0,
    MY_PARSE_BAD_MAGIC = -1,
    MY_PARSE_BAD_VERSION = -2,
    MY_PARSE_BAD_RESERVED = -3,
    MY_PARSE_TOO_LARGE = -4,
    MY_PARSE_BAD_CRC = -5
};

/* Validates magic, version, reserved and body_len <= min(MY_MAX_BODY, my_op_max_body(op))
 * as soon as 20 bytes are present; NEED_MORE only for a valid header. On OK sets *hdr,
 * *body (points into data) and *frame_len. */
int my_frame_parse(const uint8_t *data, size_t len, struct my_hdr *hdr, const uint8_t **body,
                   size_t *frame_len);
const char *my_parse_strerror(int rc);

/* Body writer. Errors are sticky: after the first failure every call is a no-op. */
struct my_wr {
    struct my_buf *b;
    int err;
};
void my_wr_u8(struct my_wr *w, uint8_t v);
void my_wr_u16(struct my_wr *w, uint16_t v);
void my_wr_u32(struct my_wr *w, uint32_t v);
void my_wr_u64(struct my_wr *w, uint64_t v);
void my_wr_str(struct my_wr *w, const char *s);               /* u16 len + bytes, no NUL */
void my_wr_bytes(struct my_wr *w, const void *p, uint32_t n); /* u32 len + bytes */

/* Body reader. Errors are sticky; reads after an error return 0 / empty. */
struct my_rd {
    const uint8_t *p;
    size_t len, off;
    int err;
};
void my_rd_init(struct my_rd *r, const uint8_t *p, size_t len);
uint8_t my_rd_u8(struct my_rd *r);
uint16_t my_rd_u16(struct my_rd *r);
uint32_t my_rd_u32(struct my_rd *r);
uint64_t my_rd_u64(struct my_rd *r);
/* NUL-terminates dst; error (dst = "") if len >= dstsz or the string has an embedded NUL. */
void my_rd_str(struct my_rd *r, char *dst, size_t dstsz);
/* Borrowed pointer into the body; error (NULL) if *n > max. */
const uint8_t *my_rd_bytes(struct my_rd *r, uint32_t *n, uint32_t max);
/* Trailing bytes are ignored for forward compatibility. */
static inline int my_rd_ok(const struct my_rd *r)
{
    return !r->err;
}

#endif
