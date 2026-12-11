#include "config.h"

#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(FILE *f)
{
    fprintf(f, "usage: myrieye-agent [-H host] [-p port] [-t token] [--machine-id ID] [-v]\n"
               "       myrieye-agent --sim N [--duration S] [--hb-ms M] [--sim-prefix P] ...\n"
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
    if (strlen(src) >= n || src[0] == '\0') {
        fprintf(stderr, "myrieye-agent: bad %s\n", what);
        return -1;
    }
    strcpy(dst, src);
    return 0;
}

int agent_config_parse(struct agent_config *c, int argc, char **argv)
{
    enum { OPT_MID = 256, OPT_SIM, OPT_DURATION, OPT_HB, OPT_PREFIX };
    static const struct option longopts[] = {
        {"machine-id", required_argument, NULL, OPT_MID},
        {"sim", required_argument, NULL, OPT_SIM},
        {"duration", required_argument, NULL, OPT_DURATION},
        {"hb-ms", required_argument, NULL, OPT_HB},
        {"sim-prefix", required_argument, NULL, OPT_PREFIX},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };
    long v;
    memset(c, 0, sizeof *c);
    strcpy(c->host, "127.0.0.1");
    c->port = AGENT_DEFAULT_PORT;
    strcpy(c->sim_prefix, "sim");
    c->level = MY_LOG_INFO;
    const char *env = getenv("MYRIEYE_TOKEN");
    if (env && env[0] && copy_opt(c->token, sizeof c->token, env, "token") < 0)
        return -1;

    optind = 1;
    int opt;
    while ((opt = getopt_long(argc, argv, "H:p:t:vh", longopts, NULL)) != -1) {
        switch (opt) {
        case 'H':
            if (copy_opt(c->host, sizeof c->host, optarg, "host") < 0)
                return -1;
            break;
        case 'p':
            if (parse_num(optarg, 1, 65535, &v) < 0)
                goto bad;
            c->port = (uint16_t)v;
            break;
        case 't':
            if (copy_opt(c->token, sizeof c->token, optarg, "token") < 0)
                return -1;
            break;
        case OPT_MID:
            if (copy_opt(c->machine_id, sizeof c->machine_id, optarg, "machine id") < 0)
                return -1;
            break;
        case OPT_SIM:
            if (parse_num(optarg, 1, MY_MAX_HOSTS, &v) < 0)
                goto bad;
            c->sim_n = (int)v;
            break;
        case OPT_DURATION:
            if (parse_num(optarg, 1, 86400, &v) < 0)
                goto bad;
            c->duration_s = (uint32_t)v;
            break;
        case OPT_HB:
            if (parse_num(optarg, 10, 3600000, &v) < 0)
                goto bad;
            c->hb_ms = (uint32_t)v;
            break;
        case OPT_PREFIX:
            if (copy_opt(c->sim_prefix, sizeof c->sim_prefix, optarg, "sim prefix") < 0)
                return -1;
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
        fprintf(stderr, "myrieye-agent: a token is required (-t or $MYRIEYE_TOKEN)\n");
        return -1;
    }
    return 0;
bad:
    usage(stderr);
    return -1;
}
