#ifndef MYRIEYE_SERVER_ROUTER_H
#define MYRIEYE_SERVER_ROUTER_H

#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "ipc.h"
#include "registry.h"
#include "tasks.h"

struct console;
struct tag_store;
struct alert_engine;

/* Master-side task routing: sends tasks to the worker that owns the host's connection,
 * records every state change in the audit log, and tells the console when tasks finish. */
struct router {
    struct registry *reg;
    struct task_table *tt;
    struct console *cs;
    struct tag_store *tags; /* groups and alerts (group_handlers.c) */
    struct alert_engine *alerts;
    int audit_fd;
    struct ipc_out out[SRV_MAX_WORKERS]; /* per worker; the master flushes them */
};

/* task_event_fn for tt_new(): audit, notify waiters, dispatch the host's next task. */
void router_on_task_change(void *ctx, const struct task *t);
/* Sends the host's oldest queued task if the host is online and idle. */
void router_dispatch(struct router *rt, uint32_t host_id);
/* Worker notifications (ROUTE_HOST_UP / ROUTE_HOST_DOWN / ROUTE_EXEC_RESULT bodies). */
void router_host_up(struct router *rt, uint32_t host_id, uint32_t gen);
void router_host_down(struct router *rt, uint32_t host_id, uint32_t gen);
void router_exec_result(struct router *rt, const uint8_t *body, size_t len);

#endif
