#ifndef MYRIEYE_CONSOLE_CLI_H
#define MYRIEYE_CONSOLE_CLI_H

#include <stdint.h>
#include <stdio.h>

#include "myrieye/proto.h"

enum { EXIT_OK = 0, EXIT_USAGE = 1, EXIT_SERVER = 2, EXIT_CONNECT = 3, EXIT_TASK = 4 };

#define CTL_DEFAULT_TIMEOUT_MS 30000

struct ctl {
    int fd;
    uint32_t req_id;
    struct my_buf rx;
};

/* Shared CLI help, argument parsing and request/reply handling. */
void ctl_usage(FILE *f);
/* Parse a nonzero decimal u32. Return 0 or -1 with errno set. */
int ctl_parse_u32(const char *s, uint32_t *out);
/* Print a malformed-reply error and return EXIT_SERVER. */
int ctl_bad_reply(void);
/* Return an EXIT_* code. On EXIT_OK, body borrows c->rx until the next call. */
int ctl_call(struct ctl *c, uint16_t op, const struct my_buf *req, struct my_hdr *h,
             const uint8_t **body);
int ctl_recv(struct ctl *c, uint32_t req_id, struct my_hdr *h, const uint8_t **body);

#endif
