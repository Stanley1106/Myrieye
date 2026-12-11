#include "agent.h"
#include "config.h"
#include "sim.h"

int main(int argc, char **argv)
{
    struct agent_config cfg;
    int rc = agent_config_parse(&cfg, argc, argv);
    if (rc != 0)
        return rc > 0 ? 0 : 2;
    my_log_set_level(cfg.level);
    my_log_set_tag("agent");
    return cfg.sim_n > 0 ? sim_run(&cfg) : agent_run_real(&cfg);
}
