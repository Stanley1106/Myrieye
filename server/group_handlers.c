#include "group_handlers.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "alerts.h"
#include "console.h"
#include "myrieye/log.h"
#include "myrieye/msg.h"
#include "tags.h"

static uint64_t last_eval_ms;

static void on_alert(void *ctx, const struct alert *a)
{
    (void)ctx;
    if (a->kind == MY_ALERT_OFFLINE)
        MY_WARN("alert %s id=%u host_id=%u host=%s offline for_s=%u", my_alert_state_name(a->state),
                a->id, a->host_id, a->hostname, a->for_ms / 1000);
    else
        MY_WARN("alert %s id=%u host_id=%u host=%s %s=%u.%u%% threshold=%u.%u%% for_s=%u",
                my_alert_state_name(a->state), a->id, a->host_id, a->hostname,
                my_alert_kind_name(a->kind), a->value_pm / 10, a->value_pm % 10,
                a->threshold_pm / 10, a->threshold_pm % 10, a->for_ms / 1000);
}

int groups_init(struct router *rt, const char *tags_path,
                const struct alert_rule rules[MY_ALERT_KINDS])
{
    rt->tags = tags_new(tags_path);
    rt->alerts = rt->tags ? ae_new(rules, on_alert, NULL) : NULL;
    if (!rt->alerts) {
        groups_free(rt);
        return -1;
    }
    last_eval_ms = 0;
    return 0;
}

void groups_free(struct router *rt)
{
    ae_free(rt->alerts);
    tags_free(rt->tags);
    rt->alerts = NULL;
    rt->tags = NULL;
}

void groups_tick(struct router *rt, uint64_t now_mono, uint64_t now_wall)
{
    static struct my_host_info page[MY_HOST_PAGE];
    if (!rt->alerts || now_mono - last_eval_ms < GROUPS_EVAL_MS)
        return;
    last_eval_ms = now_mono;
    uint32_t offset = 0, total, n;
    do {
        n = reg_page(rt->reg, offset, page, MY_HOST_PAGE, &total);
        for (uint32_t i = 0; i < n; i++)
            ae_observe(rt->alerts, &page[i], now_mono, now_wall);
        offset += n;
    } while (n && offset < total);
}

int group_on_tag(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    struct cclient *cl = ctx;
    struct router *rt = console_router(cl->cs);
    struct my_ctl_tag req;
    struct my_host_info hi;
    if (my_dec_ctl_tag(body, h->body_len, &req) < 0) {
        console_error(cl, h->req_id, MY_ERR_BAD_REQUEST, "bad tag request");
        return 0;
    }
    if (reg_lookup(rt->reg, req.host_id, &hi, NULL, NULL) < 0) {
        console_error(cl, h->req_id, MY_ERR_NO_HOST, "unknown host");
        return 0;
    }
    int rc = req.action == MY_TAG_ADD ? tags_add(rt->tags, hi.machine_id, req.tag)
                                      : tags_del(rt->tags, hi.machine_id, req.tag);
    if (rc < 0) {
        char msg[128];
        uint16_t code = MY_ERR_INTERNAL;
        if (errno == ENOSPC) {
            code = MY_ERR_FULL;
            snprintf(msg, sizeof msg, "host already has %d tags", MY_TAGS_PER_HOST);
        } else if (errno == ENOENT) {
            code = MY_ERR_BAD_REQUEST;
            snprintf(msg, sizeof msg, "host %u has no tag %s", req.host_id, req.tag);
        } else if (errno == EINVAL) {
            code = MY_ERR_BAD_REQUEST;
            snprintf(msg, sizeof msg, "machine id cannot be tagged");
        } else {
            snprintf(msg, sizeof msg, "cannot save tags: %s", strerror(errno));
        }
        console_error(cl, h->req_id, code, msg);
        return 0;
    }
    MY_INFO("tag %s host_id=%u machine_id=%s tag=%s", req.action == MY_TAG_ADD ? "add" : "remove",
            req.host_id, hi.machine_id, req.tag);
    return console_reply(cl, MY_OP_CTL_TAG_RESP, h->req_id, NULL);
}

int group_on_tags(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    static struct my_host_info hosts[MY_HOST_PAGE];
    static struct my_host_tags out[MY_HOST_PAGE];
    struct cclient *cl = ctx;
    struct router *rt = console_router(cl->cs);
    struct my_page_req req;
    if (my_dec_page_req(body, h->body_len, &req) < 0) {
        console_error(cl, h->req_id, MY_ERR_BAD_REQUEST, "bad page request");
        return 0;
    }
    uint32_t total, n = reg_page(rt->reg, req.offset, hosts, MY_HOST_PAGE, &total);
    for (uint32_t i = 0; i < n; i++) {
        out[i].host_id = hosts[i].host_id;
        out[i].n = tags_get(rt->tags, hosts[i].machine_id, out[i].tags);
    }
    struct my_buf b;
    my_buf_init(&b, MY_MAX_BODY);
    int rc = my_enc_tag_page(&b, total, out, n);
    if (rc == 0)
        rc = console_reply(cl, MY_OP_CTL_TAGS_RESP, h->req_id, &b);
    else
        console_error(cl, h->req_id, MY_ERR_INTERNAL, "cannot encode tags");
    my_buf_free(&b);
    return rc < 0 ? -1 : 0;
}

int group_on_alerts(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    static struct my_alert_info out[MY_ALERT_PAGE];
    struct cclient *cl = ctx;
    struct router *rt = console_router(cl->cs);
    struct my_page_req req;
    if (my_dec_page_req(body, h->body_len, &req) < 0) {
        console_error(cl, h->req_id, MY_ERR_BAD_REQUEST, "bad page request");
        return 0;
    }
    uint32_t total,
        n = ae_page(rt->alerts, req.filter_host_id, req.offset, out, MY_ALERT_PAGE, &total);
    struct my_buf b;
    my_buf_init(&b, MY_MAX_BODY);
    int rc = my_enc_alert_list(&b, total, out, n);
    if (rc == 0)
        rc = console_reply(cl, MY_OP_CTL_ALERTS_RESP, h->req_id, &b);
    else
        console_error(cl, h->req_id, MY_ERR_INTERNAL, "cannot encode alerts");
    my_buf_free(&b);
    return rc < 0 ? -1 : 0;
}
