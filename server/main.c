#include "config.h"
#include "master.h"

int main(int argc, char **argv)
{
    struct srv_config cfg;
    int rc = srv_config_parse(&cfg, argc, argv);
    if (rc != 0)
        return rc > 0 ? 0 : 2;
    my_log_set_level(cfg.level);
    my_log_set_tag("master");
    return master_run(&cfg);
}
