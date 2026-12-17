#ifndef MYRIEYE_SERVER_GROUP_HANDLERS_H
#define MYRIEYE_SERVER_GROUP_HANDLERS_H

#include <stdint.h>

#include "myrieye/proto.h"
#include "router.h"

/* Groups and alerts (0x0600-0x06FF), master only. The tag store and alert engine hang off the
 * router (rt->tags, rt->alerts). */

#define GROUPS_EVAL_MS 1000

/* Creates rt->tags and rt->alerts. 0 or -1. */
int groups_init(struct router *rt, const char *tags_path,
                const struct alert_rule rules[MY_ALERT_KINDS]);
void groups_free(struct router *rt);
/* Master timer: evaluates the alert rules against every known host each GROUPS_EVAL_MS. */
void groups_tick(struct router *rt, uint64_t now_mono, uint64_t now_wall);

/* Requests from ctl clients; register in console_handlers. ctx is a struct cclient *. */
int group_on_tag(void *ctx, const struct my_hdr *h, const uint8_t *body);
int group_on_tags(void *ctx, const struct my_hdr *h, const uint8_t *body);
int group_on_alerts(void *ctx, const struct my_hdr *h, const uint8_t *body);

#endif
