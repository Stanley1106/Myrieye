#include "groups.h"

#include <stdio.h>
#include <string.h>

#include "format.h"
#include "myrieye/clock.h"
#include "myrieye/msg.h"

static int send_tag(struct ctl *c, uint8_t action, int argc, char **argv)
{
    struct my_ctl_tag t = {.action = action};
    if (argc != 3 || ctl_parse_u32(argv[1], &t.host_id) < 0) {
        ctl_usage(stderr);
        return EXIT_USAGE;
    }
    if (!my_tag_valid(argv[2])) {
        fprintf(stderr, "error: a tag is 1-%d characters of A-Z a-z 0-9 _ . -\n", MY_TAG_LEN - 1);
        return EXIT_USAGE;
    }
    strcpy(t.tag, argv[2]);
    struct my_buf req;
    struct my_hdr h;
    const uint8_t *body;
    my_buf_init(&req, 64);
    my_enc_ctl_tag(&req, &t);
    int rc = ctl_call(c, MY_OP_CTL_TAG, &req, &h, &body);
    my_buf_free(&req);
    return rc;
}

int cmd_tag(struct ctl *c, int argc, char **argv)
{
    return send_tag(c, MY_TAG_ADD, argc, argv);
}

int cmd_untag(struct ctl *c, int argc, char **argv)
{
    return send_tag(c, MY_TAG_DEL, argc, argv);
}

/* Calls fn for every host's tag record, page by page. */
static int each_host_tags(struct ctl *c, void (*fn)(const struct my_host_tags *, void *), void *arg)
{
    static struct my_host_tags ht;
    struct my_page_req pr = {0, 0};
    struct my_buf req;
    int rc = EXIT_OK;
    my_buf_init(&req, 16);
    for (;;) {
        struct my_hdr h;
        const uint8_t *body;
        struct my_rd r;
        uint32_t total, n;
        my_buf_clear(&req);
        my_enc_page_req(&req, &pr);
        if ((rc = ctl_call(c, MY_OP_CTL_TAGS, &req, &h, &body)) != EXIT_OK)
            break;
        my_rd_init(&r, body, h.body_len);
        if (my_dec_tag_page_hdr(&r, &total, &n) < 0) {
            rc = ctl_bad_reply();
            break;
        }
        for (uint32_t i = 0; i < n; i++) {
            if (my_dec_host_tags_rd(&r, &ht) < 0) {
                rc = ctl_bad_reply();
                goto out;
            }
            fn(&ht, arg);
        }
        pr.offset += n;
        if (n == 0 || pr.offset >= total)
            break;
    }
out:
    my_buf_free(&req);
    return rc;
}

struct match {
    const char *tag;
    uint32_t *ids, max, n;
};

static void collect(const struct my_host_tags *ht, void *arg)
{
    struct match *m = arg;
    for (uint8_t k = 0; k < ht->n; k++)
        if (strcmp(ht->tags[k], m->tag) == 0 && m->n < m->max)
            m->ids[m->n++] = ht->host_id;
}

int groups_hosts_with_tag(struct ctl *c, const char *tag, uint32_t *ids, uint32_t max, uint32_t *n)
{
    if (!my_tag_valid(tag)) {
        fprintf(stderr, "error: invalid tag \"%s\"\n", tag);
        return EXIT_USAGE;
    }
    struct match m = {tag, ids, max, 0};
    int rc = each_host_tags(c, collect, &m);
    *n = m.n;
    return rc;
}

static void print_row(const struct my_host_tags *ht, void *arg)
{
    const char *only = arg;
    char line[MY_TAGS_PER_HOST * MY_TAG_LEN + 8] = "";
    int hit = !only;
    for (uint8_t k = 0; k < ht->n; k++) {
        hit |= only && strcmp(ht->tags[k], only) == 0;
        if (k)
            strcat(line, ",");
        strcat(line, ht->tags[k]);
    }
    if (ht->n && hit)
        printf("%-5u %s\n", ht->host_id, line);
}

int cmd_tags(struct ctl *c, int argc, char **argv)
{
    if (argc > 2) {
        ctl_usage(stderr);
        return EXIT_USAGE;
    }
    const char *only = argc == 2 ? argv[1] : NULL;
    if (only && !my_tag_valid(only)) {
        fprintf(stderr, "error: invalid tag \"%s\"\n", only);
        return EXIT_USAGE;
    }
    printf("%-5s %s\n", "ID", "TAGS");
    return each_host_tags(c, print_row, (void *)only);
}

#define ALERT_ROW "%-5s %-5s %-20.20s %-8s %-9s %7s %9s %6s %8s\n"

static void alert_row(const struct my_alert_info *a, uint64_t now)
{
    char id[12], host[12], value[12] = "-", thr[12] = "-", forv[12], age[16];
    snprintf(id, sizeof id, "%u", a->alert_id);
    snprintf(host, sizeof host, "%u", a->host_id);
    if (a->kind != MY_ALERT_OFFLINE) {
        snprintf(value, sizeof value, "%u.%u%%", a->value_pm / 10, a->value_pm % 10);
        snprintf(thr, sizeof thr, ">=%u.%u%%", a->threshold_pm / 10, a->threshold_pm % 10);
    }
    snprintf(forv, sizeof forv, "%us", a->for_ms / 1000);
    fmt_age(age, sizeof age, now > a->changed_wall_ms ? now - a->changed_wall_ms : 0);
    printf(ALERT_ROW, id, host, a->hostname, my_alert_kind_name(a->kind),
           my_alert_state_name(a->state), value, thr, forv, age);
}

int cmd_alerts(struct ctl *c, int argc, char **argv)
{
    static struct my_alert_info a;
    struct my_page_req pr = {0, 0};
    if (argc > 2 || (argc == 2 && ctl_parse_u32(argv[1], &pr.filter_host_id) < 0)) {
        ctl_usage(stderr);
        return EXIT_USAGE;
    }
    struct my_buf req;
    int rc = EXIT_OK;
    uint64_t now = my_wall_ms();
    my_buf_init(&req, 16);
    printf(ALERT_ROW, "ID", "HOST", "HOSTNAME", "KIND", "STATE", "VALUE", "THRESHOLD", "FOR",
           "CHANGED");
    for (;;) {
        struct my_hdr h;
        const uint8_t *body;
        struct my_rd r;
        uint32_t total, n;
        my_buf_clear(&req);
        my_enc_page_req(&req, &pr);
        if ((rc = ctl_call(c, MY_OP_CTL_ALERTS, &req, &h, &body)) != EXIT_OK)
            break;
        my_rd_init(&r, body, h.body_len);
        if (my_dec_alert_list_hdr(&r, &total, &n) < 0) {
            rc = ctl_bad_reply();
            break;
        }
        for (uint32_t i = 0; i < n; i++) {
            if (my_dec_alert_info_rd(&r, &a) < 0) {
                rc = ctl_bad_reply();
                goto out;
            }
            alert_row(&a, now);
        }
        pr.offset += n;
        if (n == 0 || pr.offset >= total)
            break;
    }
out:
    my_buf_free(&req);
    return rc;
}
