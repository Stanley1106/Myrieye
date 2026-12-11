#include "../server/audit.h"
#include "../server/tasks.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#include "t.h"

static int n_events;
static uint8_t ev_states[16];

static void on_change(void *ctx, const struct task *t)
{
    (void)ctx;
    if (n_events < 16)
        ev_states[n_events] = t->state;
    n_events++;
}

/* Re-dispatches like the router: a final state sends the host's next queued task. */
static void redispatch(void *ctx, const struct task *t)
{
    struct task_table *tt = *(struct task_table **)ctx;
    if (tt_is_final(t->state)) {
        struct task *next = tt_next_for_host(tt, t->host_id);
        if (next)
            tt_mark_sent(tt, next, 1, 0);
    }
}

static struct task *mk(struct task_table *tt, uint32_t host, const char *cmd, uint64_t now)
{
    return tt_create(tt, host, "h", "m", cmd, 1000, now);
}

static struct my_exec_result result(uint32_t id)
{
    struct my_exec_result r = {
        .task_id = id, .exit_code = 0, .out = (const uint8_t *)"ok", .out_len = 2};
    return r;
}

static void test_tt_fifo_per_host(void)
{
    struct task_table *tt = tt_new(NULL, NULL);
    struct task *a = mk(tt, 1, "a", 0), *b = mk(tt, 1, "b", 0);
    mk(tt, 1, "c", 0);
    T_ASSERT(tt_next_for_host(tt, 1) == a);
    tt_mark_sent(tt, a, 1, 0);
    T_ASSERT(tt_next_for_host(tt, 1) == NULL);
    struct my_exec_result r = result(a->id);
    T_EQ_I(tt_finish(tt, a->id, &r), 0);
    T_EQ_U(a->state, MY_TASK_DONE);
    T_EQ_U(a->out_len, 2u);
    T_ASSERT(tt_next_for_host(tt, 1) == b);
    T_EQ_U(tt_queued_for(tt, 1), 2u);
    tt_free(tt);
}

static void test_tt_hosts_independent(void)
{
    struct task_table *tt = tt_new(NULL, NULL);
    struct task *a = mk(tt, 1, "a", 0), *b = mk(tt, 2, "b", 0);
    tt_mark_sent(tt, a, 1, 0);
    T_ASSERT(tt_next_for_host(tt, 2) == b);
    uint64_t q, run;
    tt_counts(tt, &q, &run);
    T_EQ_U(q, 1u);
    T_EQ_U(run, 1u);
    tt_free(tt);
}

static void test_tt_timeout(void)
{
    struct task_table *tt = tt_new(NULL, NULL);
    struct task *a = mk(tt, 1, "a", 0);
    uint32_t id = a->id;
    tt_mark_sent(tt, a, 1, 0);
    tt_tick(tt, 2999);
    T_EQ_U(tt_get(tt, id)->state, MY_TASK_SENT);
    tt_tick(tt, 3000);
    T_EQ_U(tt_get(tt, id)->state, MY_TASK_TIMEOUT);
    T_EQ_U(tt_get(tt, id)->fail_code, MY_ERR_TIMEOUT);
    struct my_exec_result r = result(id);
    T_EQ_I(tt_finish(tt, id, &r), -1);
    tt_free(tt);
}

static void test_tt_queue_ttl(void)
{
    struct task_table *tt = tt_new(NULL, NULL);
    uint32_t id = mk(tt, 1, "a", 0)->id;
    tt_tick(tt, TASK_QUEUE_TTL_MS - 1);
    T_EQ_U(tt_get(tt, id)->state, MY_TASK_QUEUED);
    tt_tick(tt, TASK_QUEUE_TTL_MS);
    T_EQ_U(tt_get(tt, id)->state, MY_TASK_EXPIRED);
    tt_free(tt);
}

static void test_tt_fail_running(void)
{
    struct task_table *tt = tt_new(NULL, NULL);
    struct task *a = mk(tt, 1, "a", 0), *b = mk(tt, 1, "b", 0);
    tt_mark_sent(tt, a, 1, 0);
    tt_fail_running(tt, 1, MY_ERR_DISCONNECTED);
    T_EQ_U(a->state, MY_TASK_FAILED);
    T_EQ_U(a->fail_code, MY_ERR_DISCONNECTED);
    T_EQ_U(b->state, MY_TASK_QUEUED);
    tt_free(tt);
}

static void test_tt_queue_cap(void)
{
    struct task_table *tt = tt_new(NULL, NULL);
    for (int i = 0; i < TASK_MAX_QUEUED_PER_HOST; i++)
        T_ASSERT(mk(tt, 1, "x", 0) != NULL);
    errno = 0;
    T_ASSERT(mk(tt, 1, "x", 0) == NULL);
    T_EQ_I(errno, ENOSPC);
    T_ASSERT(mk(tt, 2, "x", 0) != NULL);
    tt_free(tt);
}

static void test_tt_evicts_finished(void)
{
    struct task_table *tt = tt_new(NULL, NULL);
    for (uint32_t i = 0; i < 300; i++) {
        struct task *t = mk(tt, 1, "x", 0);
        tt_mark_sent(tt, t, 1, 0);
        struct my_exec_result r = result(t->id);
        tt_finish(tt, t->id, &r);
    }
    for (uint32_t id = 1; id <= 44; id++)
        if (tt_get(tt, id) != NULL)
            T_FAIL("task %u should have been evicted", id);
    T_ASSERT(tt_get(tt, 45) != NULL);
    T_ASSERT(tt_get(tt, 300) != NULL);
    tt_free(tt);
}

static void test_tt_events(void)
{
    n_events = 0;
    struct task_table *tt = tt_new(on_change, NULL);
    struct task *a = mk(tt, 1, "a", 0);
    tt_mark_sent(tt, a, 1, 0);
    struct my_exec_result r = result(a->id);
    tt_finish(tt, a->id, &r);
    T_EQ_I(n_events, 3);
    T_EQ_U(ev_states[0], MY_TASK_QUEUED);
    T_EQ_U(ev_states[1], MY_TASK_SENT);
    T_EQ_U(ev_states[2], MY_TASK_DONE);
    tt_free(tt);
}

static void test_tt_page_filter(void)
{
    const struct task *out[8];
    uint32_t total;
    struct task_table *tt = tt_new(NULL, NULL);
    for (int i = 0; i < 5; i++)
        mk(tt, (uint32_t)(i % 2) + 1, "x", 0);
    T_EQ_U(tt_page(tt, 0, 0, out, 8, &total), 5u);
    T_EQ_U(total, 5u);
    T_EQ_U(out[0]->id, 5u); /* newest first */
    T_EQ_U(tt_page(tt, 2, 0, out, 8, &total), 2u);
    T_EQ_U(total, 2u);
    T_EQ_U(out[0]->id, 4u);
    T_EQ_U(tt_page(tt, 0, 3, out, 8, &total), 2u);
    T_EQ_U(out[0]->id, 2u);
    tt_free(tt);
}

static void test_tt_running_for(void)
{
    struct task_table *tt = tt_new(NULL, NULL);
    struct task *a = mk(tt, 1, "a", 0);
    mk(tt, 1, "b", 0);
    T_ASSERT(tt_running_for(tt, 1) == NULL);
    tt_mark_sent(tt, a, 4, 0);
    T_ASSERT(tt_running_for(tt, 1) == a);
    T_EQ_U(tt_running_for(tt, 1)->gen, 4u);
    T_ASSERT(tt_running_for(tt, 2) == NULL);
    tt_free(tt);
}

static void test_audit_line_escaping(void)
{
    char path[64], line[512];
    snprintf(path, sizeof path, "/tmp/myrieye-audit-test-%d.log", (int)getpid());
    unlink(path);
    int fd = audit_open(path);
    T_ASSERT(fd >= 0);
    struct task_table *tt = tt_new(NULL, NULL);
    struct task *t = tt_create(tt, 3, "host-3", "mid-3", "a\tb\nc\\", 1000, 0);
    audit_task(fd, t);
    close(fd);
    FILE *f = fopen(path, "r");
    T_ASSERT(f != NULL);
    T_ASSERT(fgets(line, sizeof line, f) != NULL);
    fclose(f);
    unlink(path);
    const char *want = "\tmid-3\thost-3\tQUEUED\t0\t0\ta\\tb\\nc\\\\\n";
    size_t ll = strlen(line), wl = strlen(want);
    T_ASSERT(ll > wl);
    T_EQ_STR(line + ll - wl, want);
    int tabs = 0;
    for (size_t i = 0; i < ll; i++)
        tabs += line[i] == '\t';
    T_EQ_I(tabs, 7);
    T_ASSERT(strncmp(line + 24, "\t1\t", 3) == 0); /* iso time, then task id */
    tt_free(tt);
}

static void test_tt_fail_running_only_the_running_task(void)
{
    struct task_table *tt = NULL;
    tt = tt_new(redispatch, &tt);
    struct task *a = mk(tt, 7, "a", 0), *b = mk(tt, 7, "b", 0), *c = mk(tt, 7, "c", 0);
    uint32_t ia = a->id, ib = b->id, ic = c->id;
    tt_mark_sent(tt, a, 1, 0);
    tt_fail_running(tt, 7, MY_ERR_DISCONNECTED);
    T_EQ_I(tt_get(tt, ia)->state, MY_TASK_FAILED);
    T_EQ_I(tt_get(tt, ib)->state, MY_TASK_SENT); /* dispatched next, must stay running */
    T_EQ_I(tt_get(tt, ic)->state, MY_TASK_QUEUED);
    tt_free(tt);
}

int main(void)
{
    T_RUN(test_tt_fifo_per_host);
    T_RUN(test_tt_hosts_independent);
    T_RUN(test_tt_timeout);
    T_RUN(test_tt_queue_ttl);
    T_RUN(test_tt_fail_running);
    T_RUN(test_tt_queue_cap);
    T_RUN(test_tt_evicts_finished);
    T_RUN(test_tt_events);
    T_RUN(test_tt_page_filter);
    T_RUN(test_tt_running_for);
    T_RUN(test_tt_fail_running_only_the_running_task);
    T_RUN(test_audit_line_escaping);
    T_DONE();
}
