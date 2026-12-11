#ifndef MYRIEYE_SERVER_MASTER_H
#define MYRIEYE_SERVER_MASTER_H

#include "config.h"

#define MASTER_SHUTDOWN_GRACE_MS 5000

/* Creates the IPC objects and listeners, forks the workers, runs until SIGINT/SIGTERM, then
 * shuts down and releases every IPC object. Returns the process exit code. */
int master_run(const struct srv_config *c);

#endif
