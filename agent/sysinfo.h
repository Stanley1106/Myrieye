#ifndef MYRIEYE_AGENT_SYSINFO_H
#define MYRIEYE_AGENT_SYSINFO_H

#include <stdint.h>

#include "myrieye/msg.h"

/* machine_id from /etc/machine-id (falls back to the hostname); os is "Linux <release>". */
int sysinfo_identity(char machine_id[MY_STR], char hostname[MY_STR], char os[MY_STR]);

struct cpu_sample {
    uint64_t idle, total;
};

/* CPU use since *prev (updated), memory in use, disk use of "/", uptime. */
int sysinfo_metrics(struct cpu_sample *prev, struct my_metrics *m);

#endif
