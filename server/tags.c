#include "tags.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "myrieye/log.h"

struct tag_entry {
    char machine_id[MY_STR];
    uint8_t n;
    char tags[MY_TAGS_PER_HOST][MY_TAG_LEN];
};

/* Entries are kept sorted by machine id for binary search. */
struct tag_store {
    char *path;
    struct tag_entry *v;
    size_t n, cap;
};

static int machine_ok(const char *m)
{
    size_t n = strnlen(m, MY_STR);
    return n > 0 && n < MY_STR && !strpbrk(m, "\t\n\r");
}

/* Index of machine_id, or -(insertion point) - 1. */
static long find(const struct tag_store *ts, const char *machine_id)
{
    size_t lo = 0, hi = ts->n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        int c = strcmp(ts->v[mid].machine_id, machine_id);
        if (c == 0)
            return (long)mid;
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return -(long)lo - 1;
}

static int tag_index(const struct tag_entry *e, const char *tag)
{
    for (int i = 0; i < e->n; i++)
        if (strcmp(e->tags[i], tag) == 0)
            return i;
    return -1;
}

static int save(const struct tag_store *ts)
{
    if (!ts->path)
        return 0;
    char tmp[4200];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", ts->path) >= (int)sizeof tmp) {
        errno = ENAMETOOLONG;
        return -1;
    }
    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;
    for (size_t i = 0; i < ts->n; i++) {
        const struct tag_entry *e = &ts->v[i];
        if (!e->n)
            continue;
        fprintf(f, "%s\t", e->machine_id);
        for (int k = 0; k < e->n; k++)
            fprintf(f, "%s%s", k ? "," : "", e->tags[k]);
        fputc('\n', f);
    }
    int err = ferror(f) ? EIO : 0;
    if (fflush(f) != 0 || fsync(fileno(f)) != 0)
        err = errno;
    if (fclose(f) != 0 && !err)
        err = errno;
    if (!err && rename(tmp, ts->path) != 0)
        err = errno;
    if (err) {
        unlink(tmp);
        errno = err;
        return -1;
    }
    return 0;
}

/* Adds without saving. */
static int add(struct tag_store *ts, const char *machine_id, const char *tag)
{
    if (!machine_ok(machine_id) || !my_tag_valid(tag)) {
        errno = EINVAL;
        return -1;
    }
    long i = find(ts, machine_id);
    if (i < 0) {
        if (ts->n >= TAGS_MAX_MACHINES) {
            errno = ENOSPC;
            return -1;
        }
        if (ts->n == ts->cap) {
            size_t cap = ts->cap ? ts->cap * 2 : 64;
            struct tag_entry *v = realloc(ts->v, cap * sizeof *v);
            if (!v)
                return -1;
            ts->v = v;
            ts->cap = cap;
        }
        i = -i - 1;
        memmove(&ts->v[i + 1], &ts->v[i], (ts->n - (size_t)i) * sizeof *ts->v);
        memset(&ts->v[i], 0, sizeof *ts->v);
        strcpy(ts->v[i].machine_id, machine_id);
        ts->n++;
    }
    struct tag_entry *e = &ts->v[i];
    if (tag_index(e, tag) >= 0)
        return 0;
    if (e->n >= MY_TAGS_PER_HOST) {
        errno = ENOSPC;
        return -1;
    }
    strcpy(e->tags[e->n++], tag);
    return 1; /* changed */
}

/* Removes without saving; the slot position is returned for undo. */
static int del(struct tag_store *ts, const char *machine_id, const char *tag, int *pos)
{
    long i = find(ts, machine_id);
    int k = i >= 0 ? tag_index(&ts->v[i], tag) : -1;
    if (k < 0) {
        errno = ENOENT;
        return -1;
    }
    struct tag_entry *e = &ts->v[i];
    memmove(e->tags[k], e->tags[k + 1], (size_t)(e->n - k - 1) * MY_TAG_LEN);
    e->n--;
    *pos = k;
    return 0;
}

static void load(struct tag_store *ts)
{
    FILE *f = fopen(ts->path, "r");
    if (!f) {
        if (errno != ENOENT)
            MY_WARN("tags %s: %s", ts->path, strerror(errno));
        return;
    }
    char line[MY_STR + MY_TAGS_PER_HOST * MY_TAG_LEN + 16];
    int lineno = 0;
    while (fgets(line, sizeof line, f)) {
        lineno++;
        line[strcspn(line, "\r\n")] = '\0';
        char *tab = strchr(line, '\t');
        if (!tab || tab == line) {
            MY_WARN("tags %s:%d: skipped", ts->path, lineno);
            continue;
        }
        *tab = '\0';
        char *save = NULL;
        for (char *t = strtok_r(tab + 1, ",", &save); t; t = strtok_r(NULL, ",", &save))
            if (add(ts, line, t) < 0)
                MY_WARN("tags %s:%d: skipped tag \"%.32s\"", ts->path, lineno, t);
    }
    fclose(f);
}

struct tag_store *tags_new(const char *path)
{
    struct tag_store *ts = calloc(1, sizeof *ts);
    if (!ts)
        return NULL;
    if (path) {
        ts->path = strdup(path);
        if (!ts->path) {
            free(ts);
            return NULL;
        }
        load(ts);
    }
    return ts;
}

void tags_free(struct tag_store *ts)
{
    if (!ts)
        return;
    free(ts->path);
    free(ts->v);
    free(ts);
}

int tags_add(struct tag_store *ts, const char *machine_id, const char *tag)
{
    int rc = add(ts, machine_id, tag);
    if (rc <= 0)
        return rc;
    if (save(ts) < 0) {
        int err = errno, pos;
        del(ts, machine_id, tag, &pos);
        errno = err;
        return -1;
    }
    return 0;
}

int tags_del(struct tag_store *ts, const char *machine_id, const char *tag)
{
    int pos;
    if (del(ts, machine_id, tag, &pos) < 0)
        return -1;
    if (save(ts) < 0) {
        int err = errno;
        struct tag_entry *e = &ts->v[find(ts, machine_id)];
        memmove(e->tags[pos + 1], e->tags[pos], (size_t)(e->n - pos) * MY_TAG_LEN);
        strcpy(e->tags[pos], tag);
        e->n++;
        errno = err;
        return -1;
    }
    return 0;
}

uint8_t tags_get(const struct tag_store *ts, const char *machine_id,
                 char out[MY_TAGS_PER_HOST][MY_TAG_LEN])
{
    long i = find(ts, machine_id);
    if (i < 0)
        return 0;
    memcpy(out, ts->v[i].tags, sizeof ts->v[i].tags);
    return ts->v[i].n;
}

int tags_has(const struct tag_store *ts, const char *machine_id, const char *tag)
{
    long i = find(ts, machine_id);
    return i >= 0 && tag_index(&ts->v[i], tag) >= 0;
}
