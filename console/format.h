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

#endif
