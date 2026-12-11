#include "config.h"

#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(FILE *f)
{
    fprintf(f, "usage: myrieyed [-b addr] [-p port] [-w workers] [-s sock] [-n shm] [-a audit]\n"
               "                [-t token] [-i heartbeat_ms] [-v]\n"
               "  token: -t or $MYRIEYE_TOKEN (required)\n");
}

static int parse_num(const char *s, long min, long max, long *out)
{
    char *end;
    long v = strtol(s, &end, 10);
    if (*s == '\0' || *end != '\0' || v < min || v > max)
        return -1;
    *out = v;
    return 0;
}

static int copy_opt(char *dst, size_t n, const char *src, const char *what)
{
    if (strlen(src) >= n) {
        fprintf(stderr, "myrieyed: %s too long\n", what);
        return -1;
    }
    strcpy(dst, src);
    return 0;
}

int srv_config_parse(struct srv_config *c, int argc, char **argv)
{
    long v;
    memset(c, 0, sizeof *c);
    strcpy(c->bind, "0.0.0.0");
    c->port = SRV_DEFAULT_PORT;
    c->workers = SRV_DEFAULT_WORKERS;
    snprintf(c->sock_path, sizeof c->sock_path, "/tmp/myrieye-%u.sock", (unsigned)getuid());
    snprintf(c->shm_name, sizeof c->shm_name, "/myrieye-%u", (unsigned)getuid());
    strcpy(c->audit_path, "./myrieye-audit.log");
    c->hb_interval_ms = SRV_DEFAULT_HB_MS;
    c->level = MY_LOG_INFO;
    const char *env = getenv("MYRIEYE_TOKEN");
    if (env && copy_opt(c->token, sizeof c->token, env, "token") < 0)
        return -1;

    optind = 1;
    int opt;
    while ((opt = getopt(argc, argv, "b:p:w:s:n:a:t:i:vh")) != -1) {
        switch (opt) {
        case 'b':
            if (copy_opt(c->bind, sizeof c->bind, optarg, "bind address") < 0)
                return -1;
            break;
        case 'p':
            if (parse_num(optarg, 0, 65535, &v) < 0)
                goto bad;
            c->port = (uint16_t)v;
            break;
        case 'w':
            if (parse_num(optarg, 1, SRV_MAX_WORKERS, &v) < 0)
                goto bad;
            c->workers = (int)v;
            break;
        case 's':
            if (copy_opt(c->sock_path, sizeof c->sock_path, optarg, "socket path") < 0)
                return -1;
            break;
        case 'n':
            if (copy_opt(c->shm_name, sizeof c->shm_name, optarg, "shm name") < 0)
                return -1;
            break;
        case 'a':
            if (copy_opt(c->audit_path, sizeof c->audit_path, optarg, "audit path") < 0)
                return -1;
            break;
        case 't':
            if (copy_opt(c->token, sizeof c->token, optarg, "token") < 0)
                return -1;
            break;
        case 'i':
            if (parse_num(optarg, 100, 3600000, &v) < 0)
                goto bad;
            c->hb_interval_ms = (uint32_t)v;
            break;
        case 'v':
            c->level = MY_LOG_DEBUG;
            break;
        case 'h':
            usage(stdout);
            return 1;
        default:
            goto bad;
        }
    }
    if (optind != argc)
        goto bad;
    if (c->token[0] == '\0') {
        fprintf(stderr, "myrieyed: a token is required (-t or $MYRIEYE_TOKEN)\n");
        return -1;
    }
    return 0;
bad:
    usage(stderr);
    return -1;
}
