#include "cli.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "myrieye/msg.h"
#include "myrieye/net.h"

void ctl_usage(FILE *f)
{
    fprintf(f, "usage: myrieye-ctl [-s socket] <command>\n"
               "commands:\n"
               "  hosts [--tag tag]               list known hosts\n"
               "  stats                           server counters\n"
               "  exec <ids|--all|--tag tag> [--timeout ms] [--async] <command...>\n"
               "                                  run a shell command; ids like 1,2,5\n"
               "  upload <host_id> [--mode NNNN] <local_path> <remote_path>\n"
               "                                  upload a file to a real agent (default 0755)\n"
               "  download <host_id> <remote_path> <local_path>\n"
               "                                  download a file from a real agent\n"
               "  tasks [host_id]                 recent tasks, newest first\n"
               "  task <id>                       one task with its output\n"
               "  tag|untag <host_id> <tag>       add or remove a host tag (group)\n"
               "  tags [tag]                      tagged hosts\n"
               "  alerts [host_id]                active alerts, then recently resolved\n"
               "exit: 0 ok, 1 usage, 2 server error, 3 cannot connect, 4 task or upload failed\n");
}

/* Sends one request and waits for its reply. Returns EXIT_OK with h and body set, or an exit code.
 */
int ctl_call(struct ctl *c, uint16_t op, const struct my_buf *req, struct my_hdr *h,
             const uint8_t **body)
{
    uint32_t id = ++c->req_id;
    if (my_send_frame(c->fd, op, id, req) < 0) {
        fprintf(stderr, "error: send: %s\n", strerror(errno));
        return EXIT_CONNECT;
    }
    int rc = ctl_recv(c, id, h, body);
    if (rc != EXIT_OK)
        return rc;
    if (h->opcode == MY_OP_ERROR) {
        struct my_error e;
        if (my_dec_error(*body, h->body_len, &e) == 0)
            fprintf(stderr, "error: %s: %s\n", my_err_name(e.code), e.msg);
        else
            fprintf(stderr, "error: malformed error reply\n");
        return EXIT_SERVER;
    }
    if (h->opcode != (op | MY_OP_RESPONSE)) {
        fprintf(stderr, "error: unexpected reply %s\n", my_op_name(h->opcode));
        return EXIT_SERVER;
    }
    return EXIT_OK;
}

int ctl_recv(struct ctl *c, uint32_t id, struct my_hdr *h, const uint8_t **body)
{
    int rc = my_recv_frame(c->fd, &c->rx, h, body);
    if (rc <= 0) {
        fprintf(stderr, "error: %s\n",
                rc == 0    ? "server closed the connection"
                : rc == -1 ? strerror(errno)
                           : my_parse_strerror(rc + 100));
        return EXIT_CONNECT;
    }
    if (h->req_id != id) {
        fprintf(stderr, "error: unexpected reply request ID\n");
        return EXIT_SERVER;
    }
    return EXIT_OK;
}

int ctl_bad_reply(void)
{
    fprintf(stderr, "error: malformed reply\n");
    return EXIT_SERVER;
}

int ctl_parse_u32(const char *s, uint32_t *out)
{
    char *end;
    errno = 0;
    unsigned long v = strtoul(s, &end, 10);
    if (*s < '0' || *s > '9' || *end || errno || v == 0 || v > UINT32_MAX) {
        errno = EINVAL;
        return -1;
    }
    *out = (uint32_t)v;
    return 0;
}
