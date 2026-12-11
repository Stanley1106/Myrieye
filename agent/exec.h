#ifndef MYRIEYE_AGENT_EXEC_H
#define MYRIEYE_AGENT_EXEC_H

#include <stdint.h>

#include "myrieye/msg.h"

struct exec_out {
    int32_t exit_code; /* exit status, 128 + signal, or -1 when timed out */
    uint8_t flags;     /* MY_EXEC_TRUNCATED, MY_EXEC_TIMED_OUT */
    uint32_t duration_ms;
    uint8_t *out; /* stdout and stderr interleaved, at most MY_MAX_OUTPUT bytes */
    uint32_t out_len;
};

/* Runs command with /bin/sh -c in its own process group. At the deadline the whole group is
 * killed. Returns -1 only if the command could not be started. Free with exec_out_free. */
int exec_run(const char *command, uint32_t timeout_ms, struct exec_out *o);
void exec_out_free(struct exec_out *o);

#endif
