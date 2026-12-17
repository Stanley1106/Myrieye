#include "../server/tags.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "t.h"

static char path[64];

static void tmp_path(void)
{
    snprintf(path, sizeof path, "/tmp/myrieye-test-tags-%d.tsv", (int)getpid());
    unlink(path);
}

static void test_tags_add_get_del(void)
{
    char out[MY_TAGS_PER_HOST][MY_TAG_LEN];
    struct tag_store *ts = tags_new(NULL);
    T_ASSERT(ts);
    T_EQ_I(tags_add(ts, "m-1", "lab"), 0);
    T_EQ_I(tags_add(ts, "m-1", "linux"), 0);
    T_EQ_I(tags_add(ts, "m-1", "lab"), 0); /* idempotent */
    T_EQ_I(tags_add(ts, "m-2", "lab"), 0);
    T_EQ_U(tags_get(ts, "m-1", out), 2);
    T_EQ_STR(out[0], "lab");
    T_EQ_STR(out[1], "linux");
    T_ASSERT(tags_has(ts, "m-2", "lab"));
    T_ASSERT(!tags_has(ts, "m-2", "linux"));
    T_ASSERT(!tags_has(ts, "m-3", "lab"));
    T_EQ_I(tags_del(ts, "m-1", "lab"), 0);
    T_EQ_U(tags_get(ts, "m-1", out), 1);
    T_EQ_STR(out[0], "linux");
    T_EQ_I(tags_del(ts, "m-1", "lab"), -1);
    T_EQ_I(errno, ENOENT);
    T_EQ_U(tags_get(ts, "m-9", out), 0);
    tags_free(ts);
}

static void test_tags_rejects_bad_input(void)
{
    struct tag_store *ts = tags_new(NULL);
    T_EQ_I(tags_add(ts, "m-1", "bad tag"), -1);
    T_EQ_I(errno, EINVAL);
    T_EQ_I(tags_add(ts, "m\t1", "lab"), -1); /* would break the TSV file */
    T_EQ_I(errno, EINVAL);
    T_EQ_I(tags_add(ts, "", "lab"), -1);
    T_EQ_I(errno, EINVAL);
    char t[8];
    for (int i = 0; i < MY_TAGS_PER_HOST; i++) {
        snprintf(t, sizeof t, "t%d", i);
        T_EQ_I(tags_add(ts, "m-1", t), 0);
    }
    T_EQ_I(tags_add(ts, "m-1", "one-more"), -1);
    T_EQ_I(errno, ENOSPC);
    tags_free(ts);
}

static void test_tags_persist_and_reload(void)
{
    char out[MY_TAGS_PER_HOST][MY_TAG_LEN];
    tmp_path();
    struct tag_store *ts = tags_new(path); /* missing file: empty store */
    T_ASSERT(ts);
    T_EQ_I(tags_add(ts, "m-b", "lab"), 0);
    T_EQ_I(tags_add(ts, "m-a", "web"), 0);
    T_EQ_I(tags_add(ts, "m-a", "prod"), 0);
    T_EQ_I(tags_del(ts, "m-b", "lab"), 0); /* machine with no tags left is not saved */
    tags_free(ts);

    ts = tags_new(path);
    T_ASSERT(ts);
    T_EQ_U(tags_get(ts, "m-a", out), 2);
    T_EQ_STR(out[0], "web");
    T_EQ_STR(out[1], "prod");
    T_EQ_U(tags_get(ts, "m-b", out), 0);
    tags_free(ts);
    unlink(path);
}

static void test_tags_load_skips_bad_lines(void)
{
    char out[MY_TAGS_PER_HOST][MY_TAG_LEN];
    tmp_path();
    FILE *f = fopen(path, "w");
    T_ASSERT(f);
    fputs("m-1\tlab,bad tag,x\nno-tab-line\n\tlab\nm-2\tdb\n", f);
    fclose(f);
    struct tag_store *ts = tags_new(path);
    T_ASSERT(ts);
    T_EQ_U(tags_get(ts, "m-1", out), 2);
    T_EQ_STR(out[1], "x");
    T_EQ_U(tags_get(ts, "m-2", out), 1);
    tags_free(ts);
    unlink(path);
}

static void test_tags_save_failure_reverts(void)
{
    struct tag_store *ts = tags_new("/nonexistent-dir/tags.tsv");
    T_ASSERT(ts);
    T_EQ_I(tags_add(ts, "m-1", "lab"), -1);
    T_ASSERT(!tags_has(ts, "m-1", "lab"));
    tags_free(ts);
}

int main(void)
{
    T_RUN(test_tags_add_get_del);
    T_RUN(test_tags_rejects_bad_input);
    T_RUN(test_tags_persist_and_reload);
    T_RUN(test_tags_load_skips_bad_lines);
    T_RUN(test_tags_save_failure_reverts);
    T_DONE();
}
