#include "../server/registry.h"

#include <errno.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

#include "myrieye/log.h"
#include "t.h"

static char shm_name[64];

static void open_reg(struct registry *r)
{
    snprintf(shm_name, sizeof shm_name, "/myrieye-test-%d", (int)getpid());
    if (reg_create(r, shm_name) != 0)
        perror("reg_create");
}

static struct my_hello hello(const char *mid)
{
    struct my_hello h;
    memset(&h, 0, sizeof h);
    snprintf(h.machine_id, sizeof h.machine_id, "%s", mid);
    snprintf(h.hostname, sizeof h.hostname, "host-%s", mid);
    strcpy(h.os, "Linux");
    return h;
}

static void test_reg_up_new_and_reuse(void)
{
    struct registry r;
    uint32_t id1, gen1, id2, gen2, id3, gen3;
    open_reg(&r);
    struct my_hello h = hello("a");
    T_EQ_I(reg_host_up(&r, &h, "1.2.3.4", 0, 100, &id1, &gen1), 0);
    T_EQ_I(reg_host_up(&r, &h, "1.2.3.4", 1, 101, &id2, &gen2), 0);
    T_EQ_U(id1, id2);
    T_EQ_U(gen1, 1u);
    T_EQ_U(gen2, 2u);
    struct my_hello hb = hello("b");
    T_EQ_I(reg_host_up(&r, &hb, "1.2.3.5", 0, 100, &id3, &gen3), 0);
    T_ASSERT(id3 != id1);
    struct my_host_info info;
    int16_t owner;
    uint32_t g;
    T_EQ_I(reg_lookup(&r, id1, &info, &owner, &g), 0);
    T_EQ_U(owner, 1u);
    T_EQ_U(g, 2u);
    T_EQ_U(info.online, 1u);
    T_EQ_STR(info.hostname, "host-a");
    T_EQ_STR(info.ip, "1.2.3.4");
    T_EQ_U(reg_gen(&r, id1), 2u);
    T_EQ_U(reg_gen(&r, 9999), 0u);
    reg_destroy(&r);
}

static void test_reg_heartbeat_stale_gen(void)
{
    struct registry r;
    uint32_t id, gen;
    struct my_metrics m = {500, 600, 700, 42}, m2 = {1, 1, 1, 1};
    struct my_host_info info;
    open_reg(&r);
    struct my_hello h = hello("a");
    reg_host_up(&r, &h, "x", 0, 1, &id, &gen);
    T_EQ_I(reg_heartbeat(&r, id, gen, &m), 0);
    errno = 0;
    T_EQ_I(reg_heartbeat(&r, id, gen + 1, &m2), -1);
    T_EQ_I(errno, ESTALE);
    reg_lookup(&r, id, &info, NULL, NULL);
    T_EQ_U(info.m.cpu_pm, 500u);
    T_EQ_U(info.m.uptime_s, 42u);
    reg_destroy(&r);
}

static void test_reg_down_only_matching_gen(void)
{
    struct registry r;
    uint32_t id, gen;
    struct my_host_info info;
    open_reg(&r);
    struct my_hello h = hello("a");
    reg_host_up(&r, &h, "x", 0, 1, &id, &gen);
    T_EQ_I(reg_host_down(&r, id, gen - 1), -1);
    reg_lookup(&r, id, &info, NULL, NULL);
    T_EQ_U(info.online, 1u);
    T_EQ_I(reg_host_down(&r, id, gen), 0);
    reg_lookup(&r, id, &info, NULL, NULL);
    T_EQ_U(info.online, 0u);
    reg_destroy(&r);
}

static void fill(struct registry *r, int n)
{
    char mid[32];
    uint32_t id, gen;
    for (int i = 0; i < n; i++) {
        snprintf(mid, sizeof mid, "m%d", i);
        struct my_hello h = hello(mid);
        reg_host_up(r, &h, "x", 0, 1, &id, &gen);
    }
}

static void test_reg_full_reclaims_oldest_offline(void)
{
    struct registry r;
    uint32_t id_old, id_new, id_x, gen;
    open_reg(&r);
    fill(&r, MY_MAX_HOSTS);
    struct my_hello h5 = hello("m5"), h9 = hello("m9");
    reg_host_up(&r, &h5, "x", 0, 1, &id_old, &gen);
    reg_host_down(&r, id_old, gen);
    reg_host_up(&r, &h9, "x", 0, 1, &id_new, &gen);
    reg_host_down(&r, id_new, gen);
    /* make m5 the oldest offline slot */
    for (int i = 0; i < MY_MAX_HOSTS; i++)
        if (r.sh->hosts[i].host_id == id_old)
            r.sh->hosts[i].last_seen_mono_ms = 1;
    struct my_hello hx = hello("new-machine");
    T_EQ_I(reg_host_up(&r, &hx, "x", 0, 1, &id_x, &gen), 0);
    T_ASSERT(id_x != id_old);
    T_EQ_I(reg_lookup(&r, id_old, NULL, NULL, NULL), -1);
    T_EQ_I(reg_lookup(&r, id_new, NULL, NULL, NULL), 0);
    reg_destroy(&r);
}

static void test_reg_full_all_online(void)
{
    struct registry r;
    uint32_t id, gen;
    open_reg(&r);
    fill(&r, MY_MAX_HOSTS);
    struct my_hello hx = hello("one-too-many");
    errno = 0;
    T_EQ_I(reg_host_up(&r, &hx, "x", 0, 1, &id, &gen), -1);
    T_EQ_I(errno, ENOSPC);
    reg_destroy(&r);
}

static void test_reg_worker_died(void)
{
    struct registry r;
    uint32_t a, b, gen, ids[8];
    struct my_host_info info;
    open_reg(&r);
    struct my_hello ha = hello("a"), hb = hello("b");
    reg_host_up(&r, &ha, "x", 0, 1, &a, &gen);
    reg_host_up(&r, &hb, "x", 1, 2, &b, &gen);
    T_EQ_U(reg_worker_died(&r, 1, ids, 8), 1u);
    T_EQ_U(ids[0], b);
    reg_lookup(&r, b, &info, NULL, NULL);
    T_EQ_U(info.online, 0u);
    reg_lookup(&r, a, &info, NULL, NULL);
    T_EQ_U(info.online, 1u);
    uint64_t known, online;
    reg_counts(&r, &known, &online);
    T_EQ_U(known, 2u);
    T_EQ_U(online, 1u);
    T_EQ_U(reg_online_ids(&r, ids, 8), 1u);
    T_EQ_U(ids[0], a);
    reg_destroy(&r);
}

static void test_reg_page(void)
{
    static struct my_host_info out[MY_HOST_PAGE];
    struct registry r;
    uint32_t total;
    open_reg(&r);
    fill(&r, 1500);
    T_EQ_U(reg_page(&r, 0, out, MY_HOST_PAGE, &total), 1024u);
    T_EQ_U(total, 1500u);
    uint32_t first_of_second = 0;
    T_EQ_U(reg_page(&r, 1024, out, MY_HOST_PAGE, &total), 476u);
    first_of_second = out[0].host_id;
    T_EQ_U(reg_page(&r, 1500, out, MY_HOST_PAGE, &total), 0u);
    T_ASSERT(first_of_second != 0);
    reg_destroy(&r);
}

static void test_reg_shared_across_fork(void)
{
    struct registry r;
    open_reg(&r);
    pid_t pid = fork();
    if (pid == 0) {
        uint32_t id, gen;
        struct my_hello h = hello("child");
        _exit(reg_host_up(&r, &h, "x", 0, getpid(), &id, &gen) == 0 ? 0 : 1);
    }
    int st;
    waitpid(pid, &st, 0);
    T_ASSERT(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    uint64_t known, online;
    reg_counts(&r, &known, &online);
    T_EQ_U(known, 1u);
    reg_destroy(&r);
}

static void test_reg_robust_owner_death(void)
{
    struct registry r;
    open_reg(&r);
    pid_t pid = fork();
    if (pid == 0) {
        reg_lock(&r);
        _exit(0); /* die holding the lock */
    }
    int st;
    waitpid(pid, &st, 0);
    reg_lock(&r);
    reg_unlock(&r);
    uint32_t id, gen;
    struct my_hello h = hello("after");
    T_EQ_I(reg_host_up(&r, &h, "x", 0, 1, &id, &gen), 0);
    reg_destroy(&r);
}

static void test_reg_destroy_unlinks(void)
{
    struct registry r;
    char path[128];
    open_reg(&r);
    snprintf(path, sizeof path, "/dev/shm%s", shm_name);
    T_EQ_I(access(path, F_OK), 0);
    reg_destroy(&r);
    T_EQ_I(access(path, F_OK), -1);
}

static void test_reg_create_replaces_stale(void)
{
    struct registry r1, r2;
    open_reg(&r1);
    r1.owner = 0; /* simulate a crash: mapping gone, object left behind */
    reg_destroy(&r1);
    T_EQ_I(reg_create(&r2, shm_name), 0);
    uint64_t known, online;
    reg_counts(&r2, &known, &online);
    T_EQ_U(known, 0u);
    reg_destroy(&r2);
}

int main(void)
{
    my_log_set_level(MY_LOG_ERROR); /* expected WARNs (stale shm, dead owner) */
    T_RUN(test_reg_up_new_and_reuse);
    T_RUN(test_reg_heartbeat_stale_gen);
    T_RUN(test_reg_down_only_matching_gen);
    T_RUN(test_reg_full_reclaims_oldest_offline);
    T_RUN(test_reg_full_all_online);
    T_RUN(test_reg_worker_died);
    T_RUN(test_reg_page);
    T_RUN(test_reg_shared_across_fork);
    T_RUN(test_reg_robust_owner_death);
    T_RUN(test_reg_destroy_unlinks);
    T_RUN(test_reg_create_replaces_stale);
    T_DONE();
}
