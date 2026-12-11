#include <stdio.h>

#include "agent.h"
#include "config.h"

int main(int argc, char **argv)
{
    struct agent_config cfg;
    int rc = agent_config_parse(&cfg, argc, argv);
    if (rc != 0)
        return rc > 0 ? 0 : 2;
    my_log_set_level(cfg.level);
    my_log_set_tag("agent");
    if (cfg.sim_n > 0) {
        fprintf(stderr, "myrieye-agent: --sim is not available yet\n");
        return 2;
    }
    return agent_run_real(&cfg);
}
