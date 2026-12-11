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
    X(SHUTDOWN, 0x0205, 0)           X(ERROR, 0xFFFF, 256)
/* clang-format on */

enum my_opcode {
#define MY_X_ENUM(n, v, m) MY_OP_##n = v,
    MY_OPCODES(MY_X_ENUM)
#undef MY_X_ENUM
};

const char *my_op_name(uint16_t op);     /* "HELLO"; "UNKNOWN" otherwise */
uint32_t my_op_max_body(uint16_t op);    /* table value; MY_MAX_BODY for unknown */

#endif
