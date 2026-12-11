#include "../agent/exec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "myrieye/clock.h"
#include "t.h"

static void test_exec_echo(void)
{
    struct exec_out o;
    T_EQ_I(exec_run("echo hi", 5000, &o), 0);
    T_EQ_I(o.exit_code, 0);
    T_EQ_U(o.flags, 0u);
    T_EQ_U(o.out_len, 3u);
    T_EQ_MEM(o.out, "hi\n", 3);
    exec_out_free(&o);
}

static void test_exec_exit_code(void)
{
    struct exec_out o;
    T_EQ_I(exec_run("exit 3", 5000, &o), 0);
    T_EQ_I(o.exit_code, 3);
    T_EQ_U(o.out_len, 0u);
    exec_out_free(&o);
}

static void test_exec_stderr(void)
{
    struct exec_out o;
    T_EQ_I(exec_run("echo e 1>&2", 5000, &o), 0);
    T_EQ_U(o.out_len, 2u);
    T_EQ_MEM(o.out, "e\n", 2);
    exec_out_free(&o);
}

static int orphan_count(const char *pattern)
{
    char cmd[128];
    snprintf(cmd, sizeof cmd, "pgrep -f '%s' | wc -l", pattern);
    FILE *p = popen(cmd, "r");
    int n = -1;
    if (p) {
        if (fscanf(p, "%d", &n) != 1)
            n = -1;
        pclose(p);
    }
    return n;
}

/* A sleep with a duration unique to this run, so pgrep matches nothing else. */
static void unique_sleep(char *cmd, size_t n, char *pat, size_t pn)
{
    static int k;
    snprintf(cmd, n, "sleep 7.%05d%d", (int)getpid() % 100000, ++k);
    snprintf(pat, pn, "[s]%s", cmd + 1);
}

static void test_exec_timeout(void)
{
    struct exec_out o;
    char cmd[64], pat[64];
    unique_sleep(cmd, sizeof cmd, pat, sizeof pat);
    uint64_t t0 = my_now_ms();
    T_EQ_I(exec_run(cmd, 200, &o), 0);
    T_ASSERT(my_now_ms() - t0 < 1000);
    T_EQ_U(o.flags & MY_EXEC_TIMED_OUT, MY_EXEC_TIMED_OUT);
    T_EQ_I(o.exit_code, -1);
    T_ASSERT(o.duration_ms < 1000);
    T_EQ_I(orphan_count(pat), 0);
    exec_out_free(&o);
}

static void test_exec_timeout_kills_group(void)
{
    struct exec_out o;
    char one[64], cmd[160], pat[64];
    unique_sleep(one, sizeof one, pat, sizeof pat);
    snprintf(cmd, sizeof cmd, "%s & %s", one, one);
    uint64_t t0 = my_now_ms();
    /* the background sleep keeps the pipe open; only a group kill ends it */
    T_EQ_I(exec_run(cmd, 200, &o), 0);
    T_ASSERT(my_now_ms() - t0 < 1000);
    T_EQ_U(o.flags & MY_EXEC_TIMED_OUT, MY_EXEC_TIMED_OUT);
    T_EQ_I(orphan_count(pat), 0);
    exec_out_free(&o);
}

static void test_exec_truncates(void)
{
    struct exec_out o;
    T_EQ_I(exec_run("head -c 100000 /dev/zero", 5000, &o), 0);
    T_EQ_U(o.out_len, 65536u);
    T_EQ_U(o.flags & MY_EXEC_TRUNCATED, MY_EXEC_TRUNCATED);
    T_EQ_I(o.exit_code, 0);
    exec_out_free(&o);
}

static void test_exec_signal(void)
{
    struct exec_out o;
    T_EQ_I(exec_run("kill -9 $$", 5000, &o), 0);
    T_EQ_I(o.exit_code, 137);
    exec_out_free(&o);
}

int main(void)
{
    T_RUN(test_exec_echo);
    T_RUN(test_exec_exit_code);
    T_RUN(test_exec_stderr);
    T_RUN(test_exec_timeout);
    T_RUN(test_exec_timeout_kills_group);
    T_RUN(test_exec_truncates);
    T_RUN(test_exec_signal);
    T_DONE();
}
