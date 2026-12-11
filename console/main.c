/* myrieye-ctl: operator CLI. Talks to the master over its Unix socket. */
#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "format.h"
#include "myrieye/clock.h"
#include "myrieye/msg.h"
#include "myrieye/net.h"

enum { EXIT_OK = 0, EXIT_USAGE = 1, EXIT_SERVER = 2, EXIT_CONNECT = 3 };

struct ctl {
    int fd;
    uint32_t req_id;
    struct my_buf rx;
};

static void usage(FILE *f)
{
    fprintf(f, "usage: myrieye-ctl [-s socket] <command>\n"
               "commands:\n"
               "  hosts             list known hosts\n"
               "  stats             server counters\n");
}

/* Sends one request and waits for its reply. Returns EXIT_OK with h and body set, or an exit code. */
static int call(struct ctl *c, uint16_t op, const struct my_buf *req, struct my_hdr *h,
                const uint8_t **body)
{
    uint32_t id = ++c->req_id;
    if (my_send_frame(c->fd, op, id, req) < 0) {
        fprintf(stderr, "error: send: %s\n", strerror(errno));
        return EXIT_CONNECT;
    }
    int rc = my_recv_frame(c->fd, &c->rx, h, body);
    if (rc <= 0) {
        fprintf(stderr, "error: %s\n",
                rc == 0    ? "server closed the connection"
                : rc == -1 ? strerror(errno)
                           : my_parse_strerror(rc + 100));
        return EXIT_CONNECT;
    }
    if (h->opcode == MY_OP_ERROR) {
        struct my_error e;
        if (my_dec_error(*body, h->body_len, &e) == 0)
            fprintf(stderr, "error: %s: %s\n", my_err_name(e.code), e.msg);
        else
            fprintf(stderr, "error: malformed error reply\n");
        return EXIT_SERVER;
    }
    if (h->opcode != (op | MY_OP_RESPONSE) || h->req_id != id) {
        fprintf(stderr, "error: unexpected reply %s\n", my_op_name(h->opcode));
        return EXIT_SERVER;
    }
    return EXIT_OK;
}

static int bad_reply(void)
{
    fprintf(stderr, "error: malformed reply\n");
    return EXIT_SERVER;
}

static int cmd_hosts(struct ctl *c)
{
    struct my_page_req pr = {0, 0};
    struct my_buf req;
    int rc = EXIT_OK, header = 0;
    uint64_t now = my_wall_ms();
    my_buf_init(&req, 16);
    for (;;) {
        struct my_hdr h;
        const uint8_t *body;
        my_buf_clear(&req);
        my_enc_page_req(&req, &pr);
        if ((rc = call(c, MY_OP_CTL_HOSTS, &req, &h, &body)) != EXIT_OK)
            break;
        struct my_rd r;
        uint32_t total, n;
        my_rd_init(&r, body, h.body_len);
        if (my_dec_host_page_hdr(&r, &total, &n) < 0) {
            rc = bad_reply();
            break;
        }
        if (!header++)
            fmt_hosts_header(stdout);
        for (uint32_t i = 0; i < n; i++) {
            struct my_host_info hi;
            if (my_dec_host_info_rd(&r, &hi) < 0) {
                rc = bad_reply();
                goto out;
            }
            fmt_host_row(stdout, &hi, now);
        }
        pr.offset += n;
        if (n == 0 || pr.offset >= total)
            break;
    }
out:
    my_buf_free(&req);
    return rc;
}

static int cmd_stats(struct ctl *c)
{
    struct my_hdr h;
    const uint8_t *body;
    struct my_stats s;
    int rc = call(c, MY_OP_CTL_STATS, NULL, &h, &body);
    if (rc != EXIT_OK)
        return rc;
    if (my_dec_stats(body, h.body_len, &s) < 0)
        return bad_reply();
    fmt_stats(stdout, &s);
    return EXIT_OK;
}

int main(int argc, char **argv)
{
    char sock[108];
    snprintf(sock, sizeof sock, "/tmp/myrieye-%u.sock", (unsigned)getuid());
    int opt;
    while ((opt = getopt(argc, argv, "+s:h")) != -1) {
        switch (opt) {
        case 's':
            if (strlen(optarg) >= sizeof sock) {
                fprintf(stderr, "error: socket path too long\n");
                return EXIT_USAGE;
            }
            strcpy(sock, optarg);
            break;
        case 'h':
            usage(stdout);
            return EXIT_OK;
        default:
            usage(stderr);
            return EXIT_USAGE;
        }
    }
    if (optind >= argc) {
        usage(stderr);
        return EXIT_USAGE;
    }
    const char *cmd = argv[optind];
    int (*fn)(struct ctl *) = NULL;
    if (strcmp(cmd, "hosts") == 0 && optind + 1 == argc)
        fn = cmd_hosts;
    else if (strcmp(cmd, "stats") == 0 && optind + 1 == argc)
        fn = cmd_stats;
    if (!fn) {
        usage(stderr);
        return EXIT_USAGE;
    }

    struct ctl c = {.fd = my_unix_connect(sock)};
    if (c.fd < 0) {
        fprintf(stderr, "error: cannot connect to %s: %s\n", sock, strerror(errno));
        return EXIT_CONNECT;
    }
    my_set_timeouts(c.fd, 10000, 10000);
    my_buf_init(&c.rx, MY_HDR_LEN + MY_MAX_BODY);
    int rc = fn(&c);
    my_buf_free(&c.rx);
    close(c.fd);
    return rc;
}
