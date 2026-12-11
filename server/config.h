#ifndef MYRIEYE_SERVER_CONFIG_H
#define MYRIEYE_SERVER_CONFIG_H

#include <stdint.h>

#include "myrieye/log.h"
#include "myrieye/msg.h"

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
    char token[MY_STR];
    uint32_t hb_interval_ms;
    enum my_log_level level;
};

/* -b bind -p port -w workers -s sock -n shm -a audit -t token -i hb_ms -v (debug) -h.
 * The token falls back to $MYRIEYE_TOKEN. Returns 0, 1 for -h (usage printed), -1 on error. */
int srv_config_parse(struct srv_config *c, int argc, char **argv);

#endif
