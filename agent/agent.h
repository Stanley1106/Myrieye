#ifndef MYRIEYE_AGENT_AGENT_H
#define MYRIEYE_AGENT_AGENT_H

#include "config.h"

#define AGENT_IO_TIMEOUT_MS 5000

/* Real agent: connect, heartbeat, reconnect with backoff, until SIGINT/SIGTERM. Returns the
 * process exit code. */
int agent_run_real(const struct agent_config *c);

#endif
