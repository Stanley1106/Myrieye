#ifndef MYRIEYE_AGENT_CONFIG_H
#define MYRIEYE_AGENT_CONFIG_H

#include <stdint.h>

#include "myrieye/log.h"
#include "myrieye/msg.h"

#define AGENT_DEFAULT_PORT 9500

struct agent_config {
    char host[256];
    uint16_t port;
    char token[MY_STR];
    char machine_id[MY_STR]; /* "" = read from the system */
    int sim_n;               /* 0 = real agent */
    uint32_t duration_s, hb_ms;
    char sim_prefix[32];
    enum my_log_level level;
};

/* -H host -p port -t token --machine-id ID --sim N --duration S --hb-ms M --sim-prefix P -v -h.
 * The token falls back to $MYRIEYE_TOKEN. Returns 0, 1 for -h (usage printed), -1 on error. */
int agent_config_parse(struct agent_config *c, int argc, char **argv);

#endif
