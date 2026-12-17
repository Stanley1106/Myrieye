#ifndef MYRIEYE_SERVER_CONFIG_H
#define MYRIEYE_SERVER_CONFIG_H

#include <stdint.h>

#include "alerts.h"
#include "myrieye/log.h"
#include "myrieye/msg.h"
#include "myrieye/security.h"

#define SRV_DEFAULT_PORT 9500
#define SRV_DEFAULT_WORKERS 4
#define SRV_MAX_WORKERS 64
#define SRV_DEFAULT_HB_MS 5000

struct srv_config {
    char bind[64];
    uint16_t port;
    int workers;
    char sock_path[108];
    char shm_name[64];
    char audit_path[256];
    char tags_path[256];
    struct alert_rule alert_rules[MY_ALERT_KINDS];
    const char *keys_path;
    struct my_keys *keys;
    SSL_CTX *tls;
    uint32_t hb_interval_ms;
    enum my_log_level level;
};

/* -b bind -p port -w workers -s sock -n shm -a audit -g tags -A rule (repeatable) -i hb_ms
 * -v (debug) -h.
 * Credentials are loaded from MYRIEYE_KEYS and TLS environment variables. Returns 0, 1 for -h
 * (usage printed), -1 on error. */
int srv_config_parse(struct srv_config *c, int argc, char **argv);

#endif
