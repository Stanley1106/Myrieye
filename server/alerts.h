#ifndef MYRIEYE_SERVER_ALERTS_H
#define MYRIEYE_SERVER_ALERTS_H

#include <stdint.h>

#include "myrieye/msg.h"

#define ALERT_KEEP_RESOLVED 256

/* A metric alert is active while value >= threshold_pm; offline ignores threshold_pm. */
struct alert_rule {
    uint8_t enabled;
    uint16_t threshold_pm;
    uint32_t for_ms; /* the condition must hold this long before PENDING becomes FIRING */
};

/* offline 30 s; cpu 95% for 60 s; mem 90% for 60 s; disk 90% for 30 s. */
void alert_rules_default(struct alert_rule r[MY_ALERT_KINDS]);
/* "disk=90:30" (percent:seconds), "offline=30" (seconds), "cpu=off". 0 or -1/EINVAL. */
int alert_rule_parse(struct alert_rule r[MY_ALERT_KINDS], const char *spec);

struct alert {
    uint32_t id, host_id;
    char machine_id[MY_STR], hostname[MY_STR];
    uint8_t kind, state; /* enum my_alert_kind, enum my_alert_state */
    uint16_t value_pm, threshold_pm;
    uint32_t for_ms;
    uint64_t pending_mono_ms, started_wall_ms, changed_wall_ms;
};

/* Called when an alert becomes FIRING or RESOLVED (a PENDING alert that clears is dropped
 * silently, which is what filters short spikes). */
typedef void (*alert_event_fn)(void *ctx, const struct alert *a);

struct alert_engine;

struct alert_engine *ae_new(const struct alert_rule rules[MY_ALERT_KINDS], alert_event_fn fn,
                            void *ctx);
void ae_free(struct alert_engine *ae);
/* Evaluates every rule for one known host. While a host is offline its metric alerts keep
 * their state (the values are stale); only the offline rule moves. A host id now held by
 * another machine resolves the old machine's alerts first. */
void ae_observe(struct alert_engine *ae, const struct my_host_info *h, uint64_t now_mono,
                uint64_t now_wall);
/* Active alerts newest first, then the last ALERT_KEEP_RESOLVED resolved ones newest first.
 * filter_host 0 = all. Returns how many were written; *total = all matching. */
uint32_t ae_page(struct alert_engine *ae, uint32_t filter_host, uint32_t offset,
                 struct my_alert_info *out, uint32_t max, uint32_t *total);

#endif
