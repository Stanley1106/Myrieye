#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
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
    const char *cert = getenv("MYRIEYE_CERT"), *key = getenv("MYRIEYE_KEY");
    cfg.tls = cert && key ? my_tls_server(cert, key) : NULL;
    cfg.keys = my_keys_load(cfg.keys_path);
    if (!cfg.tls || !cfg.keys) {
        fprintf(stderr, "invalid or missing TLS credentials / MYRIEYE_KEYS\n");
        SSL_CTX_free(cfg.tls);
        my_keys_free(cfg.keys);
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    rc = master_run(&cfg);
    SSL_CTX_free(cfg.tls);
    my_keys_free(cfg.keys);
    return rc;
}
