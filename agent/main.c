#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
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
    const char *ca = getenv("MYRIEYE_CA");
    cfg.tls = ca ? my_tls_client(ca) : NULL;
    cfg.keys = my_keys_load(cfg.keys_path);
    if (!cfg.tls || !cfg.keys) {
        fprintf(stderr, "invalid or missing TLS credentials / MYRIEYE_KEYS\n");
        SSL_CTX_free(cfg.tls);
        my_keys_free(cfg.keys);
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    rc = cfg.sim_n > 0 ? sim_run(&cfg) : agent_run_real(&cfg);
    SSL_CTX_free(cfg.tls);
    my_keys_free(cfg.keys);
    return rc;
}
