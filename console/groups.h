#ifndef MYRIEYE_CONSOLE_GROUPS_H
#define MYRIEYE_CONSOLE_GROUPS_H

#include <stdint.h>

#include "cli.h"

/* Groups and alerts commands (0x0600 range). */
int cmd_tag(struct ctl *c, int argc, char **argv);    /* tag <host_id> <tag> */
int cmd_untag(struct ctl *c, int argc, char **argv);  /* untag <host_id> <tag> */
int cmd_tags(struct ctl *c, int argc, char **argv);   /* tags [tag] */
int cmd_alerts(struct ctl *c, int argc, char **argv); /* alerts [host_id] */

/* Ids of the hosts carrying tag, in host id order. Returns an EXIT_* code; EXIT_USAGE with a
 * message for an invalid tag. */
int groups_hosts_with_tag(struct ctl *c, const char *tag, uint32_t *ids, uint32_t max, uint32_t *n);

#endif
