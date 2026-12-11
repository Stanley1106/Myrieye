#ifndef MYRIEYE_AGENT_SIM_H
#define MYRIEYE_AGENT_SIM_H

#include "config.h"

#define SIM_STACK_SIZE (256 * 1024)

/* Stress test: c->sim_n threads, each one simulated host with its own connection. Prints a
 * line per second and a summary. Returns 0 when every connection succeeded. */
int sim_run(const struct agent_config *c);

#endif
