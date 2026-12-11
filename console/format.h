#ifndef MYRIEYE_CONSOLE_FORMAT_H
#define MYRIEYE_CONSOLE_FORMAT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "myrieye/msg.h"

/* Pure text formatting for myrieye-ctl (no I/O besides the given stream). */
void fmt_age(char *out, size_t n, uint64_t ms); /* 4s / 3m / 2h */
void fmt_hosts_header(FILE *f);
void fmt_host_row(FILE *f, const struct my_host_info *h, uint64_t now_wall_ms);
void fmt_stats(FILE *f, const struct my_stats *s);
void fmt_tasks_header(FILE *f);
void fmt_task_row(FILE *f, const struct my_task_info *t);
/* Every field, then a blank line and the raw output. */
void fmt_task_detail(FILE *f, const struct my_task_info *t);
/* One line after a single-host exec: "[host] task=N exit=X (D ms)" or "[host] task=N STATE". */
void fmt_exec_summary(FILE *f, const struct my_task_info *t);

#endif
