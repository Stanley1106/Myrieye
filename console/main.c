/* myrieye-ctl: operator CLI. Talks to the master over its Unix socket. */
#include <errno.h>
#include <getopt.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "cli.h"
#include "format.h"
#include "groups.h"
#include "upload.h"
#include "download.h"
#include "myrieye/clock.h"
#include "myrieye/msg.h"
#include "myrieye/net.h"

static int cmd_hosts(struct ctl *c, int argc, char **argv)
{
    static uint32_t tagged[MY_MAX_HOSTS];
    uint32_t n_tagged = 0;
    const char *tag = NULL;
    if (argc == 3 && strcmp(argv[1], "--tag") == 0) {
        tag = argv[2];
    } else if (argc != 1) {
        ctl_usage(stderr);
        return EXIT_USAGE;
    }
    if (tag) {
        int trc = groups_hosts_with_tag(c, tag, tagged, MY_MAX_HOSTS, &n_tagged);
        if (trc != EXIT_OK)
            return trc;
    }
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
        if ((rc = ctl_call(c, MY_OP_CTL_HOSTS, &req, &h, &body)) != EXIT_OK)
            break;
        struct my_rd r;
        uint32_t total, n;
        my_rd_init(&r, body, h.body_len);
        if (my_dec_host_page_hdr(&r, &total, &n) < 0) {
            rc = ctl_bad_reply();
            break;
        }
        if (!header++)
            fmt_hosts_header(stdout);
        for (uint32_t i = 0; i < n; i++) {
            struct my_host_info hi;
            if (my_dec_host_info_rd(&r, &hi) < 0) {
                rc = ctl_bad_reply();
                goto out;
            }
            int keep = !tag;
            for (uint32_t k = 0; k < n_tagged && !keep; k++)
                keep = tagged[k] == hi.host_id;
            if (keep)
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

static int cmd_stats(struct ctl *c, int argc, char **argv)
{
    (void)argc;
    (void)argv;
    struct my_hdr h;
    const uint8_t *body;
    struct my_stats s;
    int rc = ctl_call(c, MY_OP_CTL_STATS, NULL, &h, &body);
    if (rc != EXIT_OK)
        return rc;
    if (my_dec_stats(body, h.body_len, &s) < 0)
        return ctl_bad_reply();
    fmt_stats(stdout, &s);
    return EXIT_OK;
}

/* "1,2,5" → ids. */
static int parse_ids(const char *s, struct my_ctl_exec *x)
{
    char buf[4096], *save = NULL;
    if (strlen(s) >= sizeof buf)
        return -1;
    strcpy(buf, s);
    for (char *tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        if (x->n_hosts >= MY_MAX_HOSTS || ctl_parse_u32(tok, &x->host_ids[x->n_hosts]) < 0)
            return -1;
        x->n_hosts++;
    }
    return x->n_hosts ? 0 : -1;
}

/* Reads a task list reply and prints rows (with a header if *header is 0). */
static int print_task_list(const struct my_hdr *h, const uint8_t *body, int *header,
                           uint32_t *total, uint32_t *n, struct my_task_info *last)
{
    struct my_rd r;
    my_rd_init(&r, body, h->body_len);
    if (my_dec_task_list_hdr(&r, total, n) < 0)
        return ctl_bad_reply();
    if (!(*header)++)
        fmt_tasks_header(stdout);
    for (uint32_t i = 0; i < *n; i++) {
        if (my_dec_task_info_rd(&r, last) < 0)
            return ctl_bad_reply();
        fmt_task_row(stdout, last);
    }
    return EXIT_OK;
}

static int cmd_exec(struct ctl *c, int argc, char **argv)
{
    static struct my_ctl_exec x;
    int i = 1, async = 0;
    memset(&x, 0, sizeof x);
    x.timeout_ms = CTL_DEFAULT_TIMEOUT_MS;
    /* options and the host list come first; the first other word starts the command */
    for (; i < argc; i++) {
        if (strcmp(argv[i], "--all") == 0 && !x.n_hosts) {
            x.all = 1;
        } else if (strcmp(argv[i], "--tag") == 0 && i + 1 < argc && !x.all && !x.n_hosts) {
            int trc = groups_hosts_with_tag(c, argv[++i], x.host_ids, MY_MAX_HOSTS, &x.n_hosts);
            if (trc != EXIT_OK)
                return trc;
            if (!x.n_hosts) {
                fprintf(stderr, "error: no host has tag %s\n", argv[i]);
                return EXIT_SERVER;
            }
        } else if (strcmp(argv[i], "--async") == 0) {
            async = 1;
        } else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc) {
            if (ctl_parse_u32(argv[++i], &x.timeout_ms) < 0)
                goto usage;
        } else if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        } else if (!x.all && !x.n_hosts) {
            if (parse_ids(argv[i], &x) < 0)
                goto usage;
        } else {
            break;
        }
    }
    if ((!x.all && !x.n_hosts) || i >= argc)
        goto usage;
    size_t len = 0;
    for (; i < argc; i++) {
        size_t n = strlen(argv[i]);
        if (len + n + 1 >= sizeof x.command) {
            fprintf(stderr, "error: command longer than %d bytes\n", MY_MAX_CMD - 1);
            return EXIT_USAGE;
        }
        if (len)
            x.command[len++] = ' ';
        memcpy(x.command + len, argv[i], n);
        len += n;
    }
    x.wait = !async;

    struct my_buf req;
    struct my_hdr h;
    const uint8_t *body;
    my_buf_init(&req, MY_MAX_BODY);
    int rc = my_enc_ctl_exec(&req, &x);
    if (rc < 0) {
        my_buf_free(&req);
        fprintf(stderr, "error: cannot encode request\n");
        return EXIT_USAGE;
    }
    if (x.wait)
        my_set_timeouts(c->fd, 0, 10000); /* results may take as long as the queue allows */
    rc = ctl_call(c, MY_OP_CTL_EXEC, &req, &h, &body);
    my_buf_free(&req);
    if (rc != EXIT_OK)
        return rc;

    struct my_rd r;
    uint32_t total, n;
    static struct my_task_info t;
    my_rd_init(&r, body, h.body_len);
    if (my_dec_task_list_hdr(&r, &total, &n) < 0)
        return ctl_bad_reply();
    int single = x.wait && !x.all && x.n_hosts == 1 && n == 1;
    if (!single)
        fmt_tasks_header(stdout);
    int failed = 0;
    for (uint32_t k = 0; k < n; k++) {
        if (my_dec_task_info_rd(&r, &t) < 0)
            return ctl_bad_reply();
        failed |= t.state != MY_TASK_DONE || t.exit_code != 0;
        if (single) {
            fwrite(t.out, 1, t.out_len, stdout);
            if (t.out_len && t.out[t.out_len - 1] != '\n')
                putchar('\n');
            fmt_exec_summary(stdout, &t);
        } else {
            fmt_task_row(stdout, &t);
        }
    }
    return x.wait && failed ? EXIT_TASK : EXIT_OK;
usage:
    ctl_usage(stderr);
    return EXIT_USAGE;
}

static int cmd_tasks(struct ctl *c, int argc, char **argv)
{
    static struct my_task_info last;
    struct my_page_req pr = {0, 0};
    if (argc > 2 || (argc == 2 && ctl_parse_u32(argv[1], &pr.filter_host_id) < 0)) {
        ctl_usage(stderr);
        return EXIT_USAGE;
    }
    struct my_buf req;
    int rc = EXIT_OK, header = 0;
    my_buf_init(&req, 16);
    for (;;) {
        struct my_hdr h;
        const uint8_t *body;
        uint32_t total, n;
        my_buf_clear(&req);
        my_enc_page_req(&req, &pr);
        if ((rc = ctl_call(c, MY_OP_CTL_TASKS, &req, &h, &body)) != EXIT_OK ||
            (rc = print_task_list(&h, body, &header, &total, &n, &last)) != EXIT_OK)
            break;
        pr.offset += n;
        if (n == 0 || pr.offset >= total)
            break;
    }
    my_buf_free(&req);
    return rc;
}

static int cmd_task(struct ctl *c, int argc, char **argv)
{
    static struct my_task_info t;
    uint32_t id;
    if (argc != 2 || ctl_parse_u32(argv[1], &id) < 0) {
        ctl_usage(stderr);
        return EXIT_USAGE;
    }
    struct my_buf req;
    struct my_wr w;
    struct my_hdr h;
    const uint8_t *body;
    my_buf_init(&req, 4);
    w = (struct my_wr){&req, 0};
    my_wr_u32(&w, id);
    int rc = ctl_call(c, MY_OP_CTL_TASK, &req, &h, &body);
    my_buf_free(&req);
    if (rc != EXIT_OK)
        return rc;
    if (my_dec_task_info(body, h.body_len, &t) < 0)
        return ctl_bad_reply();
    fmt_task_detail(stdout, &t);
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
            ctl_usage(stdout);
            return EXIT_OK;
        default:
            ctl_usage(stderr);
            return EXIT_USAGE;
        }
    }
    if (optind >= argc) {
        ctl_usage(stderr);
        return EXIT_USAGE;
    }
    static const struct {
        const char *name;
        int (*fn)(struct ctl *, int, char **);
        int no_args;
    } cmds[] = {
        {"hosts", cmd_hosts, 0},       {"stats", cmd_stats, 1},   {"exec", cmd_exec, 0},
        {"tasks", cmd_tasks, 0},       {"task", cmd_task, 0},     {"upload", cmd_upload, 0},
        {"download", cmd_download, 0}, {"tag", cmd_tag, 0},       {"untag", cmd_untag, 0},
        {"tags", cmd_tags, 0},         {"alerts", cmd_alerts, 0},
    };
    const char *cmd = argv[optind];
    int (*fn)(struct ctl *, int, char **) = NULL;
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++)
        if (strcmp(cmd, cmds[i].name) == 0 && (!cmds[i].no_args || optind + 1 == argc))
            fn = cmds[i].fn;
    if (!fn) {
        ctl_usage(stderr);
        return EXIT_USAGE;
    }

    struct ctl c = {.fd = my_unix_connect(sock)};
    if (c.fd < 0) {
        fprintf(stderr, "error: cannot connect to %s: %s\n", sock, strerror(errno));
        return EXIT_CONNECT;
    }
    my_set_timeouts(c.fd, 10000, 10000);
    my_buf_init(&c.rx, MY_HDR_LEN + MY_MAX_BODY);
    int rc = fn(&c, argc - optind, argv + optind);
    my_buf_free(&c.rx);
    close(c.fd);
    return rc;
}
