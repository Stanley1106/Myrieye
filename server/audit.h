#ifndef MYRIEYE_SERVER_AUDIT_H
#define MYRIEYE_SERVER_AUDIT_H

#include "tasks.h"

int audit_open(const char *path); /* O_APPEND|O_CREAT|O_CLOEXEC, 0640 */
/* One TSV line per call, written with a single write():
 * time  task_id  machine_id  hostname  STATE  exit_code  duration_ms  command
 * In command: backslash, tab, newline and CR are escaped as \\ \t \n \r. */
void audit_task(int fd, const struct task *t);

#endif
