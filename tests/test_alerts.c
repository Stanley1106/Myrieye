#include "../server/alerts.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "t.h"

static int n_events;
static struct alert last;

static void on_event(void *ctx, const struct alert *a)
{
    (void)ctx;
    n_events++;
    last = *a;
}

static struct alert_engine *engine2(const char *spec, const char *spec2)
{
    struct alert_rule r[MY_ALERT_KINDS];
    alert_rules_default(r);
    for (int k = 0; k < MY_ALERT_KINDS; k++)
        r[k].enabled = 0;
    if ((spec && alert_rule_parse(r, spec) < 0) || (spec2 && alert_rule_parse(r, spec2) < 0))
        return NULL;
    n_events = 0;
    return ae_new(r, on_event, NULL);
}

static struct alert_engine *engine(const char *spec)
{
    return engine2(spec, NULL);
}

static struct my_host_info host(uint32_t id, const char *machine, int online, uint16_t disk)
{
    struct my_host_info h;
    memset(&h, 0, sizeof h);
    h.host_id = id;
    h.online = (uint8_t)online;
    snprintf(h.machine_id, sizeof h.machine_id, "%s", machine);
    snprintf(h.hostname, sizeof h.hostname, "host-%s", machine);
    h.m.disk_pm = disk;
    return h;
}

static uint32_t page(struct alert_engine *ae, uint32_t filter, struct my_alert_info *out,
                     uint32_t max, uint32_t *total)
{
    return ae_page(ae, filter, 0, out, max, total);
}

static void test_alert_pending_firing_resolved(void)
{
    struct my_alert_info a[4];
    uint32_t total;
    struct alert_engine *ae = engine("disk=90:30");
    T_ASSERT(ae);
    struct my_host_info h = host(1, "m1", 1, 950);
    ae_observe(ae, &h, 1000, 5000);
    T_EQ_U(page(ae, 0, a, 4, &total), 1);
    T_EQ_U(a[0].state, MY_ALERT_PENDING);
    T_EQ_U(a[0].kind, MY_ALERT_DISK);
    T_EQ_U(a[0].value_pm, 950);
    T_EQ_U(a[0].threshold_pm, 900);
    T_EQ_U(a[0].for_ms, 30000);
    T_EQ_I(n_events, 0);
    ae_observe(ae, &h, 30999, 34999);
    T_EQ_I(n_events, 0); /* not long enough yet */
    h.m.disk_pm = 970;
    ae_observe(ae, &h, 31000, 35000);
    T_EQ_I(n_events, 1);
    T_EQ_U(last.state, MY_ALERT_FIRING);
    T_EQ_U(last.value_pm, 970);
    T_EQ_STR(last.hostname, "host-m1");
    h.m.disk_pm = 100;
    ae_observe(ae, &h, 40000, 44000);
    T_EQ_I(n_events, 2);
    T_EQ_U(last.state, MY_ALERT_RESOLVED);
    T_EQ_U(page(ae, 0, a, 4, &total), 1);
    T_EQ_U(a[0].state, MY_ALERT_RESOLVED);
    T_EQ_U(a[0].started_wall_ms, 5000);
    T_EQ_U(a[0].changed_wall_ms, 44000);
    ae_free(ae);
}

static void test_alert_short_spike_never_fires(void)
{
    struct my_alert_info a[2];
    uint32_t total;
    struct alert_engine *ae = engine("disk=90:30");
    struct my_host_info h = host(1, "m1", 1, 950);
    ae_observe(ae, &h, 0, 0);
    h.m.disk_pm = 10;
    ae_observe(ae, &h, 1000, 1000);
    T_EQ_I(n_events, 0);
    T_EQ_U(page(ae, 0, a, 2, &total), 0); /* a pending alert that clears leaves no trace */
    T_EQ_U(total, 0);
    ae_free(ae);
}

static void test_alert_zero_duration_fires_at_once(void)
{
    struct alert_engine *ae = engine("disk=50:0");
    struct my_host_info h = host(1, "m1", 1, 500); /* at the threshold counts */
    ae_observe(ae, &h, 0, 0);
    T_EQ_I(n_events, 1);
    T_EQ_U(last.state, MY_ALERT_FIRING);
    ae_free(ae);
}

static void test_alert_offline_freezes_metric_alerts(void)
{
    struct my_alert_info a[4];
    uint32_t total;
    struct alert_engine *ae = engine2("disk=90:0", "offline=10");
    struct my_host_info h = host(1, "m1", 1, 950);
    ae_observe(ae, &h, 0, 0);
    T_EQ_I(n_events, 1); /* disk FIRING */
    h.online = 0;
    h.m.disk_pm = 0; /* stale value from an offline host must not resolve anything */
    ae_observe(ae, &h, 1000, 1000);
    ae_observe(ae, &h, 11000, 11000);
    T_EQ_I(n_events, 2);
    T_EQ_U(last.kind, MY_ALERT_OFFLINE);
    T_EQ_U(last.state, MY_ALERT_FIRING);
    T_EQ_U(page(ae, 0, a, 4, &total), 2);
    T_EQ_U(a[0].kind, MY_ALERT_OFFLINE); /* newest first */
    T_EQ_U(a[1].state, MY_ALERT_FIRING);
    h.online = 1;
    h.m.disk_pm = 100;
    ae_observe(ae, &h, 12000, 12000);
    T_EQ_I(n_events, 4); /* both resolve */
    ae_free(ae);
}

static void test_alert_slot_reuse_resolves_old_machine(void)
{
    struct alert_engine *ae = engine("disk=90:0");
    struct my_host_info h = host(1, "old", 1, 990);
    ae_observe(ae, &h, 0, 0);
    T_EQ_I(n_events, 1);
    h = host(1, "new", 1, 10);
    ae_observe(ae, &h, 1000, 1000);
    T_EQ_I(n_events, 2);
    T_EQ_U(last.state, MY_ALERT_RESOLVED);
    T_EQ_STR(last.machine_id, "old");
    ae_free(ae);
}

static void test_alert_disabled_rule_ignored(void)
{
    struct my_alert_info a[2];
    uint32_t total;
    struct alert_engine *ae = engine(NULL);
    struct my_host_info h = host(1, "m1", 0, 1000);
    ae_observe(ae, &h, 0, 0);
    ae_observe(ae, &h, 999999, 999999);
    T_EQ_U(page(ae, 0, a, 2, &total), 0);
    T_EQ_I(n_events, 0);
    ae_free(ae);
}

static void test_alert_page_order_and_filter(void)
{
    struct my_alert_info a[8];
    uint32_t total;
    struct alert_engine *ae = engine("disk=90:0");
    for (uint32_t id = 1; id <= 3; id++) {
        char m[8];
        snprintf(m, sizeof m, "m%u", id);
        struct my_host_info h = host(id, m, 1, 990);
        ae_observe(ae, &h, 0, 0);
    }
    struct my_host_info h = host(1, "m1", 1, 0);
    ae_observe(ae, &h, 1000, 1000); /* host 1 resolves */
    T_EQ_U(page(ae, 0, a, 8, &total), 3);
    T_EQ_U(total, 3);
    T_EQ_U(a[0].host_id, 3); /* active, newest first */
    T_EQ_U(a[1].host_id, 2);
    T_EQ_U(a[2].host_id, 1);
    T_EQ_U(a[2].state, MY_ALERT_RESOLVED);
    T_EQ_U(ae_page(ae, 0, 1, a, 1, &total), 1); /* offset and max */
    T_EQ_U(a[0].host_id, 2);
    T_EQ_U(page(ae, 2, a, 8, &total), 1);
    T_EQ_U(total, 1);
    T_EQ_U(a[0].host_id, 2);
    ae_free(ae);
}

static void test_alert_keeps_last_resolved(void)
{
    struct my_alert_info a[MY_ALERT_PAGE];
    uint32_t total;
    struct alert_engine *ae = engine("disk=90:0");
    struct my_host_info h = host(1, "m1", 1, 0);
    for (int i = 0; i < ALERT_KEEP_RESOLVED + 10; i++) {
        h.m.disk_pm = 990;
        ae_observe(ae, &h, (uint64_t)i * 2, (uint64_t)i * 2);
        h.m.disk_pm = 0;
        ae_observe(ae, &h, (uint64_t)i * 2 + 1, (uint64_t)i * 2 + 1);
    }
    T_EQ_U(page(ae, 0, a, MY_ALERT_PAGE, &total), ALERT_KEEP_RESOLVED);
    T_EQ_U(a[0].alert_id, ALERT_KEEP_RESOLVED + 10);
    ae_free(ae);
}

static void test_alert_rule_parse(void)
{
    struct alert_rule r[MY_ALERT_KINDS];
    alert_rules_default(r);
    T_ASSERT(r[MY_ALERT_OFFLINE].enabled && r[MY_ALERT_DISK].enabled);
    T_EQ_I(alert_rule_parse(r, "cpu=80:15"), 0);
    T_EQ_U(r[MY_ALERT_CPU].threshold_pm, 800);
    T_EQ_U(r[MY_ALERT_CPU].for_ms, 15000);
    T_EQ_I(alert_rule_parse(r, "offline=5"), 0);
    T_EQ_U(r[MY_ALERT_OFFLINE].for_ms, 5000);
    T_EQ_I(alert_rule_parse(r, "mem=off"), 0);
    T_ASSERT(!r[MY_ALERT_MEM].enabled);
    T_EQ_I(alert_rule_parse(r, "mem=50:1"), 0);
    T_ASSERT(r[MY_ALERT_MEM].enabled);
    const char *bad[] = {"disk",    "disk=",       "disk=101:1", "disk=90",      "disk=90:x",
                         "gpu=1:1", "offline=5:5", "disk=-1:1",  "disk=90:86401"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        errno = 0;
        if (alert_rule_parse(r, bad[i]) != -1 || errno != EINVAL)
            T_FAIL("accepted \"%s\"", bad[i]);
    }
}

int main(void)
{
    T_RUN(test_alert_pending_firing_resolved);
    T_RUN(test_alert_short_spike_never_fires);
    T_RUN(test_alert_zero_duration_fires_at_once);
    T_RUN(test_alert_offline_freezes_metric_alerts);
    T_RUN(test_alert_slot_reuse_resolves_old_machine);
    T_RUN(test_alert_disabled_rule_ignored);
    T_RUN(test_alert_page_order_and_filter);
    T_RUN(test_alert_keeps_last_resolved);
    T_RUN(test_alert_rule_parse);
    T_DONE();
}
