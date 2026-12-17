#include "alerts.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

struct alert_engine {
    struct alert_rule rules[MY_ALERT_KINDS];
    alert_event_fn fn;
    void *ctx;
    uint32_t next_id;
    struct alert *active[MY_MAX_HOSTS][MY_ALERT_KINDS]; /* by host slot */
    struct alert resolved[ALERT_KEEP_RESOLVED];         /* ring, newest at resolved_head - 1 */
    uint32_t resolved_head, resolved_n;
    struct alert **scratch; /* for ae_page */
};

void alert_rules_default(struct alert_rule r[MY_ALERT_KINDS])
{
    r[MY_ALERT_OFFLINE] = (struct alert_rule){1, 0, 30000};
    r[MY_ALERT_CPU] = (struct alert_rule){1, 950, 60000};
    r[MY_ALERT_MEM] = (struct alert_rule){1, 900, 60000};
    r[MY_ALERT_DISK] = (struct alert_rule){1, 900, 30000};
}

static int parse_uint(const char *s, const char *end, unsigned long max, unsigned long *out)
{
    unsigned long v = 0;
    if (s == end)
        return -1;
    for (; s < end; s++) {
        if (*s < '0' || *s > '9')
            return -1;
        v = v * 10 + (unsigned long)(*s - '0');
        if (v > max)
            return -1;
    }
    *out = v;
    return 0;
}

int alert_rule_parse(struct alert_rule r[MY_ALERT_KINDS], const char *spec)
{
    const char *eq = strchr(spec, '=');
    int kind = -1;
    for (int k = 0; eq && k < MY_ALERT_KINDS; k++) {
        const char *name = my_alert_kind_name((uint8_t)k);
        if (strlen(name) == (size_t)(eq - spec) && strncmp(spec, name, (size_t)(eq - spec)) == 0)
            kind = k;
    }
    if (kind < 0)
        goto bad;
    const char *val = eq + 1, *end = val + strlen(val), *colon = strchr(val, ':');
    if (strcmp(val, "off") == 0) {
        r[kind].enabled = 0;
        return 0;
    }
    unsigned long pct = 0, secs;
    if (kind == MY_ALERT_OFFLINE) {
        if (parse_uint(val, end, 86400, &secs) < 0)
            goto bad;
    } else if (!colon || parse_uint(val, colon, 100, &pct) < 0 ||
               parse_uint(colon + 1, end, 86400, &secs) < 0) {
        goto bad;
    }
    r[kind] = (struct alert_rule){1, (uint16_t)(pct * 10), (uint32_t)secs * 1000};
    return 0;
bad:
    errno = EINVAL;
    return -1;
}

struct alert_engine *ae_new(const struct alert_rule rules[MY_ALERT_KINDS], alert_event_fn fn,
                            void *ctx)
{
    struct alert_engine *ae = calloc(1, sizeof *ae);
    if (!ae)
        return NULL;
    ae->scratch =
        calloc((size_t)MY_MAX_HOSTS * MY_ALERT_KINDS + ALERT_KEEP_RESOLVED, sizeof *ae->scratch);
    if (!ae->scratch) {
        free(ae);
        return NULL;
    }
    memcpy(ae->rules, rules, sizeof ae->rules);
    ae->fn = fn;
    ae->ctx = ctx;
    return ae;
}

void ae_free(struct alert_engine *ae)
{
    if (!ae)
        return;
    for (int s = 0; s < MY_MAX_HOSTS; s++)
        for (int k = 0; k < MY_ALERT_KINDS; k++)
            free(ae->active[s][k]);
    free(ae->scratch);
    free(ae);
}

static void notify(struct alert_engine *ae, const struct alert *a)
{
    if (ae->fn)
        ae->fn(ae->ctx, a);
}

/* FIRING → RESOLVED, moved into the ring; PENDING is dropped. Frees the active slot. */
static void end_alert(struct alert_engine *ae, struct alert **slot, uint64_t now_wall)
{
    struct alert *a = *slot;
    *slot = NULL;
    if (a->state == MY_ALERT_FIRING) {
        a->state = MY_ALERT_RESOLVED;
        a->changed_wall_ms = now_wall;
        ae->resolved[ae->resolved_head] = *a;
        ae->resolved_head = (ae->resolved_head + 1) % ALERT_KEEP_RESOLVED;
        if (ae->resolved_n < ALERT_KEEP_RESOLVED)
            ae->resolved_n++;
        notify(ae, a);
    }
    free(a);
}

static void step(struct alert_engine *ae, struct alert **slot, const struct my_host_info *h,
                 int kind, int cond, uint16_t value, uint64_t now_mono, uint64_t now_wall)
{
    const struct alert_rule *rule = &ae->rules[kind];
    struct alert *a = *slot;
    if (!cond) {
        if (a)
            end_alert(ae, slot, now_wall);
        return;
    }
    if (!a) {
        a = calloc(1, sizeof *a);
        if (!a)
            return; /* try again on the next observation */
        a->id = ++ae->next_id;
        a->host_id = h->host_id;
        memcpy(a->machine_id, h->machine_id, sizeof a->machine_id);
        a->kind = (uint8_t)kind;
        a->state = MY_ALERT_PENDING;
        a->threshold_pm = kind == MY_ALERT_OFFLINE ? 0 : rule->threshold_pm;
        a->for_ms = rule->for_ms;
        a->pending_mono_ms = now_mono;
        a->started_wall_ms = a->changed_wall_ms = now_wall;
        *slot = a;
    }
    memcpy(a->hostname, h->hostname, sizeof a->hostname);
    a->value_pm = value;
    if (a->state == MY_ALERT_PENDING && now_mono - a->pending_mono_ms >= a->for_ms) {
        a->state = MY_ALERT_FIRING;
        a->changed_wall_ms = now_wall;
        notify(ae, a);
    }
}

void ae_observe(struct alert_engine *ae, const struct my_host_info *h, uint64_t now_mono,
                uint64_t now_wall)
{
    if (h->host_id == 0)
        return;
    struct alert **row = ae->active[(h->host_id - 1) % MY_MAX_HOSTS];
    for (int k = 0; k < MY_ALERT_KINDS; k++)
        if (row[k] && (row[k]->host_id != h->host_id ||
                       strncmp(row[k]->machine_id, h->machine_id, MY_STR) != 0))
            end_alert(ae, &row[k], now_wall);
    const uint16_t values[MY_ALERT_KINDS] = {0, h->m.cpu_pm, h->m.mem_pm, h->m.disk_pm};
    for (int k = 0; k < MY_ALERT_KINDS; k++) {
        if (!ae->rules[k].enabled)
            continue;
        if (k == MY_ALERT_OFFLINE)
            step(ae, &row[k], h, k, !h->online, 0, now_mono, now_wall);
        else if (h->online)
            step(ae, &row[k], h, k, values[k] >= ae->rules[k].threshold_pm, values[k], now_mono,
                 now_wall);
    }
}

static int newest_first(const void *a, const void *b)
{
    uint32_t x = (*(struct alert *const *)a)->id, y = (*(struct alert *const *)b)->id;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void info(const struct alert *a, struct my_alert_info *o)
{
    memset(o, 0, sizeof *o);
    o->alert_id = a->id;
    o->host_id = a->host_id;
    memcpy(o->hostname, a->hostname, sizeof o->hostname);
    o->kind = a->kind;
    o->state = a->state;
    o->value_pm = a->value_pm;
    o->threshold_pm = a->threshold_pm;
    o->for_ms = a->for_ms;
    o->started_wall_ms = a->started_wall_ms;
    o->changed_wall_ms = a->changed_wall_ms;
}

uint32_t ae_page(struct alert_engine *ae, uint32_t filter_host, uint32_t offset,
                 struct my_alert_info *out, uint32_t max, uint32_t *total)
{
    size_t n = 0;
    for (int s = 0; s < MY_MAX_HOSTS; s++)
        for (int k = 0; k < MY_ALERT_KINDS; k++) {
            struct alert *a = ae->active[s][k];
            if (a && (!filter_host || a->host_id == filter_host))
                ae->scratch[n++] = a;
        }
    qsort(ae->scratch, n, sizeof *ae->scratch, newest_first);
    for (uint32_t i = 0; i < ae->resolved_n; i++) {
        uint32_t idx = (ae->resolved_head + ALERT_KEEP_RESOLVED - 1 - i) % ALERT_KEEP_RESOLVED;
        struct alert *a = &ae->resolved[idx];
        if (!filter_host || a->host_id == filter_host)
            ae->scratch[n++] = a;
    }
    *total = (uint32_t)n;
    uint32_t w = 0;
    for (size_t i = offset; i < n && w < max; i++)
        info(ae->scratch[i], &out[w++]);
    return w;
}
