#include "tasks.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "myrieye/clock.h"

struct list {
    struct task *head, *tail;
    size_t n;
};

struct task_table {
    struct list live;     /* QUEUED and SENT, oldest first */
    struct list finished; /* final states, oldest first */
    uint32_t next_id;
    task_event_fn on_change;
    void *ctx;
};

static void list_push(struct list *l, struct task *t)
{
    t->prev = l->tail;
    t->next = NULL;
    if (l->tail)
        l->tail->next = t;
    else
        l->head = t;
    l->tail = t;
    l->n++;
}

static void list_remove(struct list *l, struct task *t)
{
    if (t->prev)
        t->prev->next = t->next;
    else
        l->head = t->next;
    if (t->next)
        t->next->prev = t->prev;
    else
        l->tail = t->prev;
    t->prev = t->next = NULL;
    l->n--;
}

static void task_free(struct task *t)
{
    free(t->out);
    free(t);
}

static void emit(struct task_table *tt, const struct task *t)
{
    if (tt->on_change)
        tt->on_change(tt->ctx, t);
}

int tt_is_final(uint8_t state)
{
    return state >= MY_TASK_DONE;
}

struct task_table *tt_new(task_event_fn on_change, void *ctx)
{
    struct task_table *tt = calloc(1, sizeof *tt);
    if (!tt)
        return NULL;
    tt->next_id = 1;
    tt->on_change = on_change;
    tt->ctx = ctx;
    return tt;
}

void tt_free(struct task_table *tt)
{
    if (!tt)
        return;
    struct list *lists[] = {&tt->live, &tt->finished};
    for (int i = 0; i < 2; i++)
        for (struct task *t = lists[i]->head, *n; t; t = n) {
            n = t->next;
            task_free(t);
        }
    free(tt);
}

/* Moves a live task to a final state, notifies, then trims the finished list. */
static void finalize(struct task_table *tt, struct task *t, uint8_t state, uint16_t code)
{
    t->state = state;
    t->fail_code = code;
    t->finished_wall_ms = my_wall_ms();
    list_remove(&tt->live, t);
    list_push(&tt->finished, t);
    emit(tt, t);
    while (tt->finished.n > TASK_KEEP_FINISHED) {
        struct task *old = tt->finished.head;
        list_remove(&tt->finished, old);
        task_free(old);
    }
}

static size_t unfinished_for(struct task_table *tt, uint32_t host_id)
{
    size_t n = 0;
    for (struct task *t = tt->live.head; t; t = t->next)
        n += t->host_id == host_id;
    return n;
}

struct task *tt_create(struct task_table *tt, uint32_t host_id, const char *hostname,
                       const char *machine_id, const char *command, uint32_t timeout_ms,
                       uint64_t now_mono)
{
    if (tt->live.n >= TASK_MAX_LIVE || unfinished_for(tt, host_id) >= TASK_MAX_QUEUED_PER_HOST) {
        errno = ENOSPC;
        return NULL;
    }
    struct task *t = calloc(1, sizeof *t);
    if (!t)
        return NULL;
    t->id = tt->next_id++;
    t->host_id = host_id;
    snprintf(t->hostname, sizeof t->hostname, "%s", hostname);
    snprintf(t->machine_id, sizeof t->machine_id, "%s", machine_id);
    snprintf(t->command, sizeof t->command, "%s", command);
    t->timeout_ms = timeout_ms;
    t->state = MY_TASK_QUEUED;
    t->created_mono_ms = now_mono;
    t->created_wall_ms = my_wall_ms();
    list_push(&tt->live, t);
    emit(tt, t);
    return t;
}

struct task *tt_get(struct task_table *tt, uint32_t id)
{
    struct list *lists[] = {&tt->live, &tt->finished};
    for (int i = 0; i < 2; i++)
        for (struct task *t = lists[i]->head; t; t = t->next)
            if (t->id == id)
                return t;
    return NULL;
}

struct task *tt_next_for_host(struct task_table *tt, uint32_t host_id)
{
    struct task *first = NULL;
    for (struct task *t = tt->live.head; t; t = t->next) {
        if (t->host_id != host_id)
            continue;
        if (t->state == MY_TASK_SENT)
            return NULL;
        if (!first)
            first = t;
    }
    return first;
}

struct task *tt_running_for(struct task_table *tt, uint32_t host_id)
{
    for (struct task *t = tt->live.head; t; t = t->next)
        if (t->host_id == host_id && t->state == MY_TASK_SENT)
            return t;
    return NULL;
}

void tt_mark_sent(struct task_table *tt, struct task *t, uint32_t gen, uint64_t now_mono)
{
    t->state = MY_TASK_SENT;
    t->gen = gen;
    t->sent_mono_ms = now_mono;
    t->deadline_mono_ms = now_mono + t->timeout_ms + TASK_DEADLINE_SLACK_MS;
    emit(tt, t);
}

int tt_finish(struct task_table *tt, uint32_t task_id, const struct my_exec_result *r)
{
    struct task *t = tt_get(tt, task_id);
    if (!t || t->state != MY_TASK_SENT)
        return -1;
    t->exit_code = r->exit_code;
    t->flags = r->flags;
    t->duration_ms = r->duration_ms;
    if (r->out_len) {
        t->out = malloc(r->out_len);
        if (t->out) {
            memcpy(t->out, r->out, r->out_len);
            t->out_len = r->out_len;
        }
    }
    finalize(tt, t, MY_TASK_DONE, 0);
    return 0;
}

void tt_fail_running(struct task_table *tt, uint32_t host_id, uint16_t code)
{
    /* A host runs one task at a time. Stop after it: finalizing lets the callback dispatch the
     * next queued task, which must not be failed in the same pass. */
    struct task *t = tt_running_for(tt, host_id);
    if (t)
        finalize(tt, t, MY_TASK_FAILED, code);
}

void tt_tick(struct task_table *tt, uint64_t now_mono)
{
    for (struct task *t = tt->live.head, *n; t; t = n) {
        n = t->next;
        if (t->state == MY_TASK_SENT && now_mono >= t->deadline_mono_ms)
            finalize(tt, t, MY_TASK_TIMEOUT, MY_ERR_TIMEOUT);
        else if (t->state == MY_TASK_QUEUED && now_mono - t->created_mono_ms >= TASK_QUEUE_TTL_MS)
            finalize(tt, t, MY_TASK_EXPIRED, MY_ERR_EXPIRED);
    }
}

int tt_can_create(struct task_table *tt, const uint32_t *host_ids, uint32_t n)
{
    if (tt->live.n + n > TASK_MAX_LIVE)
        goto full;
    for (uint32_t i = 0; i < n; i++)
        if (unfinished_for(tt, host_ids[i]) >= TASK_MAX_QUEUED_PER_HOST)
            goto full;
    return 0;
full:
    errno = ENOSPC;
    return -1;
}

uint16_t tt_queued_for(struct task_table *tt, uint32_t host_id)
{
    uint16_t n = 0;
    for (struct task *t = tt->live.head; t; t = t->next)
        n += t->host_id == host_id && t->state == MY_TASK_QUEUED;
    return n;
}

void tt_counts(struct task_table *tt, uint64_t *queued, uint64_t *running)
{
    uint64_t q = 0, r = 0;
    for (struct task *t = tt->live.head; t; t = t->next) {
        q += t->state == MY_TASK_QUEUED;
        r += t->state == MY_TASK_SENT;
    }
    *queued = q;
    *running = r;
}

/* Walks finished then live from the tail: ids are monotonic and the live list is in creation
 * order, so merging by id gives newest first. */
uint32_t tt_page(struct task_table *tt, uint32_t filter_host, uint32_t offset,
                 const struct task **out, uint32_t max, uint32_t *total)
{
    const struct task *a = tt->live.tail, *b = tt->finished.tail;
    uint32_t seen = 0, n = 0;
    while (a || b) {
        const struct task *t;
        if (!b || (a && a->id > b->id)) {
            t = a;
            a = a->prev;
        } else {
            t = b;
            b = b->prev;
        }
        if (filter_host && t->host_id != filter_host)
            continue;
        if (seen >= offset && n < max)
            out[n++] = t;
        seen++;
    }
    *total = seen;
    return n;
}
