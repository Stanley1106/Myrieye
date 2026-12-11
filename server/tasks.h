#ifndef MYRIEYE_SERVER_TASKS_H
#define MYRIEYE_SERVER_TASKS_H

#include <stdint.h>

#include "myrieye/msg.h"

#define TASK_KEEP_FINISHED 256
#define TASK_MAX_QUEUED_PER_HOST 64
#define TASK_MAX_LIVE 8192
#define TASK_QUEUE_TTL_MS 300000
#define TASK_DEADLINE_SLACK_MS 2000

/* A command for one host, owned by the master. States follow enum my_task_state. */
struct task {
    uint32_t id, host_id, gen;
    char hostname[MY_STR], machine_id[MY_STR], command[MY_MAX_CMD];
    uint32_t timeout_ms;
    uint8_t state;
    uint16_t fail_code; /* enum my_err for FAILED / TIMEOUT / EXPIRED */
    int32_t exit_code;
    uint8_t flags;
    uint32_t duration_ms;
    uint64_t created_mono_ms, sent_mono_ms, deadline_mono_ms, created_wall_ms, finished_wall_ms;
    uint8_t *out;
    uint32_t out_len;
    struct task *prev, *next; /* private: live or finished list */
};

/* Called after every state change, including creation (QUEUED). It may create tasks or mark
 * tasks sent, but must not keep pointers to finished tasks: they are evicted later. */
typedef void (*task_event_fn)(void *ctx, const struct task *t);

struct task_table;

struct task_table *tt_new(task_event_fn on_change, void *ctx);
void tt_free(struct task_table *tt);
/* NULL with errno ENOSPC when the host already has TASK_MAX_QUEUED_PER_HOST unfinished tasks
 * or TASK_MAX_LIVE tasks are unfinished. */
struct task *tt_create(struct task_table *tt, uint32_t host_id, const char *hostname,
                       const char *machine_id, const char *command, uint32_t timeout_ms,
                       uint64_t now_mono);
struct task *tt_get(struct task_table *tt, uint32_t id);
/* 0 when one task for each of the n distinct hosts fits; -1 with errno ENOSPC otherwise. */
int tt_can_create(struct task_table *tt, const uint32_t *host_ids, uint32_t n);
/* Oldest QUEUED task for the host, or NULL if none or one is already SENT. */
struct task *tt_next_for_host(struct task_table *tt, uint32_t host_id);
struct task *tt_running_for(struct task_table *tt, uint32_t host_id); /* the SENT task, or NULL */
void tt_mark_sent(struct task_table *tt, struct task *t, uint32_t gen, uint64_t now_mono);
int tt_finish(struct task_table *tt, uint32_t task_id,
              const struct my_exec_result *r); /* -1 if the task is not SENT (late result) */
void tt_fail_running(struct task_table *tt, uint32_t host_id, uint16_t code); /* SENT → FAILED */
/* SENT past its deadline → TIMEOUT; QUEUED for TASK_QUEUE_TTL_MS → EXPIRED. */
void tt_tick(struct task_table *tt, uint64_t now_mono);
uint16_t tt_queued_for(struct task_table *tt, uint32_t host_id);
void tt_counts(struct task_table *tt, uint64_t *queued, uint64_t *running);
/* Newest first; filter_host 0 = all. Returns how many were written; *total = all matching. */
uint32_t tt_page(struct task_table *tt, uint32_t filter_host, uint32_t offset,
                 const struct task **out, uint32_t max, uint32_t *total);
int tt_is_final(uint8_t state);

#endif
