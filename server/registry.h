#ifndef MYRIEYE_SERVER_REGISTRY_H
#define MYRIEYE_SERVER_REGISTRY_H

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "myrieye/msg.h"

#define REG_MAGIC 0x4D595247u /* "MYRG" */
#define REG_LAYOUT 1u

struct reg_host {
    uint8_t in_use, online;
    uint32_t host_id, gen;
    char machine_id[MY_STR], hostname[MY_STR], os[MY_STR], ip[46];
    int16_t owner_worker;
    pid_t owner_pid;
    uint64_t connected_wall_ms, last_seen_wall_ms, last_seen_mono_ms;
    struct my_metrics m;
};

/* Lives in POSIX shared memory, shared by the master and every worker. */
struct reg_shared {
    uint32_t magic, layout;
    pthread_mutex_t lock; /* robust, process-shared; guards hosts[] */
    _Atomic uint64_t total_frames, hellos, heartbeats, execs, active_conns;
    struct reg_host hosts[MY_MAX_HOSTS];
};

struct registry {
    struct reg_shared *sh;
    char name[64];
    int owner; /* 1 in the process that created it: destroy unlinks */
};

/* Master: replaces a stale object (WARN), creates, initialises the robust mutex. */
int reg_create(struct registry *r, const char *shm_name);
void reg_destroy(struct registry *r); /* munmap; shm_unlink if owner */
void reg_lock(struct registry *r);    /* recovers from EOWNERDEAD */
void reg_unlock(struct registry *r);

/* host_id encodes its slot: slot = (host_id - 1) % MY_MAX_HOSTS. All calls lock internally. */
/* -1/ENOSPC when every slot holds an online host. */
int reg_host_up(struct registry *r, const struct my_hello *h, const char *ip, int16_t worker,
                pid_t pid, uint32_t *host_id, uint32_t *gen);
/* -1/ESTALE if gen differs (the connection was taken over). */
int reg_heartbeat(struct registry *r, uint32_t host_id, uint32_t gen, const struct my_metrics *m);
int reg_host_down(struct registry *r, uint32_t host_id, uint32_t gen); /* -1/ESTALE */
uint32_t reg_gen(struct registry *r, uint32_t host_id);                /* 0 if unknown */
size_t reg_worker_died(struct registry *r, int16_t worker, uint32_t *ids, size_t max);
/* out, owner, gen may be NULL; owner is -1 when offline. -1/ENOENT if unknown. */
int reg_lookup(struct registry *r, uint32_t host_id, struct my_host_info *out, int16_t *owner,
               uint32_t *gen);
/* In-use hosts in slot order; returns how many were written, *total = all in use. */
uint32_t reg_page(struct registry *r, uint32_t offset, struct my_host_info *out, uint32_t max,
                  uint32_t *total);
size_t reg_online_ids(struct registry *r, uint32_t *ids, size_t max);
void reg_counts(struct registry *r, uint64_t *known, uint64_t *online);

#endif
