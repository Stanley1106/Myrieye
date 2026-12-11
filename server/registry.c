#include "registry.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "myrieye/clock.h"
#include "myrieye/log.h"

int reg_create(struct registry *r, const char *shm_name)
{
    memset(r, 0, sizeof *r);
    snprintf(r->name, sizeof r->name, "%s", shm_name);
    int fd = shm_open(shm_name, O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0 && errno == EEXIST) {
        MY_WARN("stale shared memory %s found, replacing it", shm_name);
        shm_unlink(shm_name);
        fd = shm_open(shm_name, O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
    }
    if (fd < 0)
        return -1;
    if (ftruncate(fd, sizeof(struct reg_shared)) < 0) {
        int e = errno;
        close(fd);
        shm_unlink(shm_name);
        errno = e;
        return -1;
    }
    void *p = mmap(NULL, sizeof(struct reg_shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    int e = errno;
    close(fd);
    if (p == MAP_FAILED) {
        shm_unlink(shm_name);
        errno = e;
        return -1;
    }
    r->sh = p;
    r->owner = 1;
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_setpshared(&a, PTHREAD_PROCESS_SHARED);
    pthread_mutexattr_setrobust(&a, PTHREAD_MUTEX_ROBUST);
    pthread_mutex_init(&r->sh->lock, &a);
    pthread_mutexattr_destroy(&a);
    r->sh->magic = REG_MAGIC;
    r->sh->layout = REG_LAYOUT;
    return 0;
}

void reg_destroy(struct registry *r)
{
    if (r->sh)
        munmap(r->sh, sizeof(struct reg_shared));
    if (r->owner)
        shm_unlink(r->name);
    r->sh = NULL;
}

void reg_lock(struct registry *r)
{
    int rc = pthread_mutex_lock(&r->sh->lock);
    if (rc == EOWNERDEAD) {
        MY_WARN("registry lock owner died; recovering");
        pthread_mutex_consistent(&r->sh->lock);
    } else if (rc != 0) {
        MY_ERROR("registry lock failed: %s", strerror(rc));
    }
}

void reg_unlock(struct registry *r)
{
    pthread_mutex_unlock(&r->sh->lock);
}

static struct reg_host *slot_of(struct registry *r, uint32_t host_id)
{
    if (host_id == 0)
        return NULL;
    struct reg_host *h = &r->sh->hosts[(host_id - 1) % MY_MAX_HOSTS];
    return h->in_use && h->host_id == host_id ? h : NULL;
}

/* First use of a slot gets slot + 1; each reuse adds MY_MAX_HOSTS, so ids never repeat. */
static uint32_t next_id_for_slot(const struct reg_host *h, size_t slot)
{
    return h->host_id == 0 ? (uint32_t)slot + 1 : h->host_id + MY_MAX_HOSTS;
}

int reg_host_up(struct registry *r, const struct my_hello *hello, const char *ip, int16_t worker,
                pid_t pid, uint32_t *host_id, uint32_t *gen)
{
    struct reg_host *hosts = r->sh->hosts, *h = NULL, *free_slot = NULL, *oldest = NULL;
    reg_lock(r);
    for (size_t i = 0; i < MY_MAX_HOSTS; i++) {
        struct reg_host *s = &hosts[i];
        if (!s->in_use) {
            if (!free_slot)
                free_slot = s;
        } else if (strcmp(s->machine_id, hello->machine_id) == 0) {
            h = s;
            break;
        } else if (!s->online && (!oldest || s->last_seen_mono_ms < oldest->last_seen_mono_ms)) {
            oldest = s;
        }
    }
    if (!h) {
        h = free_slot ? free_slot : oldest;
        if (!h) {
            reg_unlock(r);
            errno = ENOSPC;
            return -1;
        }
        uint32_t id = next_id_for_slot(h, (size_t)(h - hosts));
        memset(h, 0, sizeof *h);
        h->in_use = 1;
        h->host_id = id;
        snprintf(h->machine_id, sizeof h->machine_id, "%s", hello->machine_id);
    }
    h->gen++;
    h->online = 1;
    snprintf(h->hostname, sizeof h->hostname, "%s", hello->hostname);
    snprintf(h->os, sizeof h->os, "%s", hello->os);
    snprintf(h->ip, sizeof h->ip, "%s", ip);
    h->owner_worker = worker;
    h->owner_pid = pid;
    h->connected_wall_ms = h->last_seen_wall_ms = my_wall_ms();
    h->last_seen_mono_ms = my_now_ms();
    *host_id = h->host_id;
    *gen = h->gen;
    reg_unlock(r);
    return 0;
}

int reg_heartbeat(struct registry *r, uint32_t host_id, uint32_t gen, const struct my_metrics *m)
{
    int rc = 0;
    reg_lock(r);
    struct reg_host *h = slot_of(r, host_id);
    if (!h || h->gen != gen) {
        errno = ESTALE;
        rc = -1;
    } else {
        h->m = *m;
        h->last_seen_wall_ms = my_wall_ms();
        h->last_seen_mono_ms = my_now_ms();
    }
    reg_unlock(r);
    return rc;
}

int reg_host_down(struct registry *r, uint32_t host_id, uint32_t gen)
{
    int rc = 0;
    reg_lock(r);
    struct reg_host *h = slot_of(r, host_id);
    if (!h || h->gen != gen) {
        errno = ESTALE;
        rc = -1;
    } else {
        h->online = 0;
        h->owner_worker = -1;
        h->owner_pid = 0;
    }
    reg_unlock(r);
    return rc;
}

uint32_t reg_gen(struct registry *r, uint32_t host_id)
{
    reg_lock(r);
    struct reg_host *h = slot_of(r, host_id);
    uint32_t g = h ? h->gen : 0;
    reg_unlock(r);
    return g;
}

size_t reg_worker_died(struct registry *r, int16_t worker, uint32_t *ids, size_t max)
{
    size_t n = 0;
    reg_lock(r);
    for (size_t i = 0; i < MY_MAX_HOSTS; i++) {
        struct reg_host *h = &r->sh->hosts[i];
        if (h->in_use && h->online && h->owner_worker == worker) {
            h->online = 0;
            h->owner_worker = -1;
            h->owner_pid = 0;
            if (n < max)
                ids[n++] = h->host_id;
        }
    }
    reg_unlock(r);
    return n;
}

static void to_info(const struct reg_host *h, struct my_host_info *o)
{
    memset(o, 0, sizeof *o);
    o->host_id = h->host_id;
    o->online = h->online;
    memcpy(o->machine_id, h->machine_id, sizeof o->machine_id);
    memcpy(o->hostname, h->hostname, sizeof o->hostname);
    memcpy(o->os, h->os, sizeof o->os);
    memcpy(o->ip, h->ip, sizeof o->ip);
    o->m = h->m;
    o->connected_wall_ms = h->connected_wall_ms;
    o->last_seen_wall_ms = h->last_seen_wall_ms;
}

int reg_lookup(struct registry *r, uint32_t host_id, struct my_host_info *out, int16_t *owner,
               uint32_t *gen)
{
    reg_lock(r);
    struct reg_host *h = slot_of(r, host_id);
    if (h) {
        if (out)
            to_info(h, out);
        if (owner)
            *owner = h->online ? h->owner_worker : -1;
        if (gen)
            *gen = h->gen;
    }
    reg_unlock(r);
    if (!h) {
        errno = ENOENT;
        return -1;
    }
    return 0;
}

uint32_t reg_page(struct registry *r, uint32_t offset, struct my_host_info *out, uint32_t max,
                  uint32_t *total)
{
    uint32_t seen = 0, n = 0;
    reg_lock(r);
    for (size_t i = 0; i < MY_MAX_HOSTS; i++) {
        const struct reg_host *h = &r->sh->hosts[i];
        if (!h->in_use)
            continue;
        if (seen >= offset && n < max)
            to_info(h, &out[n++]);
        seen++;
    }
    reg_unlock(r);
    *total = seen;
    return n;
}

size_t reg_online_ids(struct registry *r, uint32_t *ids, size_t max)
{
    size_t n = 0;
    reg_lock(r);
    for (size_t i = 0; i < MY_MAX_HOSTS && n < max; i++)
        if (r->sh->hosts[i].in_use && r->sh->hosts[i].online)
            ids[n++] = r->sh->hosts[i].host_id;
    reg_unlock(r);
    return n;
}

void reg_counts(struct registry *r, uint64_t *known, uint64_t *online)
{
    uint64_t k = 0, o = 0;
    reg_lock(r);
    for (size_t i = 0; i < MY_MAX_HOSTS; i++) {
        k += r->sh->hosts[i].in_use;
        o += r->sh->hosts[i].in_use && r->sh->hosts[i].online;
    }
    reg_unlock(r);
    *known = k;
    *online = o;
}
