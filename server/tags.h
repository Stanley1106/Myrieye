#ifndef MYRIEYE_SERVER_TAGS_H
#define MYRIEYE_SERVER_TAGS_H

#include <stdint.h>

#include "myrieye/msg.h"

#define TAGS_MAX_MACHINES 16384

/* Host tags, owned by the master and keyed by machine id. With a path, every change is written
 * to it (machine_id TAB tag,tag,... per line) through a temporary file and rename. */
struct tag_store;

/* Loads path if it exists (bad lines and tags are skipped with a warning). NULL path: memory
 * only. NULL with errno on failure. */
struct tag_store *tags_new(const char *path);
void tags_free(struct tag_store *ts);
/* 0 (also when already present), or -1 with errno EINVAL (bad tag or machine id), ENOSPC
 * (MY_TAGS_PER_HOST or TAGS_MAX_MACHINES reached), or the save error (change undone). */
int tags_add(struct tag_store *ts, const char *machine_id, const char *tag);
/* 0, or -1 with errno ENOENT or the save error (change undone). */
int tags_del(struct tag_store *ts, const char *machine_id, const char *tag);
/* Copies the machine's tags in insertion order; returns how many. */
uint8_t tags_get(const struct tag_store *ts, const char *machine_id,
                 char out[MY_TAGS_PER_HOST][MY_TAG_LEN]);
int tags_has(const struct tag_store *ts, const char *machine_id, const char *tag); /* 1 or 0 */

#endif
