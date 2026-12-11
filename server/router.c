#include "router.h"

#include <errno.h>
#include <string.h>

#include "audit.h"
#include "console.h"
#include "ipc.h"
#include "myrieye/clock.h"
#include "myrieye/log.h"
#include "myrieye/msg.h"

void router_dispatch(struct router *rt, uint32_t host_id)
{
    struct task *t = tt_next_for_host(rt->tt, host_id);
    if (!t)
        return;
    int16_t owner;
    uint32_t gen;
    if (reg_lookup(rt->reg, host_id, NULL, &owner, &gen) < 0 || owner < 0 ||
        owner >= SRV_MAX_WORKERS || rt->ipc_fds[owner] < 0)
        return; /* offline: stays queued until ROUTE_HOST_UP or it expires */

    struct my_exec ex = {.task_id = t->id, .timeout_ms = t->timeout_ms};
    memcpy(ex.command, t->command, sizeof ex.command);
    struct my_buf b;
    struct my_wr w;
    my_buf_init(&b, MY_MAX_BODY);
    w = (struct my_wr){&b, 0};
    my_wr_u32(&w, host_id);
    my_wr_u32(&w, gen);
    int rc = w.err ? -1 : my_enc_exec(&b, &ex);
    if (rc == 0)
        rc = ipc_send(rt->ipc_fds[owner], MY_OP_ROUTE_EXEC, t->id, &b);
    my_buf_free(&b);
    if (rc < 0) {
        MY_WARN("task %u: cannot reach worker %d: %s", t->id, owner, strerror(errno));
        return;
    }
    tt_mark_sent(rt->tt, t, gen, my_now_ms());
}

void router_on_task_change(void *ctx, const struct task *t)
{
    struct router *rt = ctx;
    if (rt->audit_fd >= 0)
        audit_task(rt->audit_fd, t);
    if (!tt_is_final(t->state))
        return;
    MY_INFO("task %u on host %u: %s", t->id, t->host_id, my_task_state_name(t->state));
    if (rt->cs)
        console_task_final(rt->cs, t);
    router_dispatch(rt, t->host_id);
}

void router_host_up(struct router *rt, uint32_t host_id, uint32_t gen)
{
    struct task *t = tt_running_for(rt->tt, host_id);
    if (t && t->gen < gen)
        tt_fail_running(rt->tt, host_id, MY_ERR_DISCONNECTED); /* dispatches the next one */
    router_dispatch(rt, host_id);
}

void router_host_down(struct router *rt, uint32_t host_id, uint32_t gen)
{
    struct task *t = tt_running_for(rt->tt, host_id);
    if (t && t->gen <= gen)
        tt_fail_running(rt->tt, host_id, MY_ERR_DISCONNECTED);
}

void router_exec_result(struct router *rt, const uint8_t *body, size_t len)
{
    struct my_rd r;
    struct my_exec_result res;
    my_rd_init(&r, body, len);
    uint32_t host_id = my_rd_u32(&r);
    if (!my_rd_ok(&r) || my_dec_exec_result(body + 4, len - 4, &res) < 0) {
        MY_WARN("malformed ROUTE_EXEC_RESULT");
        return;
    }
    struct task *t = tt_get(rt->tt, res.task_id);
    if (!t || t->host_id != host_id || tt_finish(rt->tt, res.task_id, &res) < 0)
        MY_INFO("late or unknown result for task %u from host %u", res.task_id, host_id);
}
