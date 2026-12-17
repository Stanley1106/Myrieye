#ifndef MYRIEYE_SERVER_CONSOLE_H
#define MYRIEYE_SERVER_CONSOLE_H

#include <stdint.h>

#include "conn.h"
#include "file_handlers.h"
#include "myrieye/dispatch.h"
#include "registry.h"
#include "router.h"
#include "tasks.h"

#define CONSOLE_CMD_LIST_MAX 80 /* CTL_TASKS shows at most this many command characters */
#define CONSOLE_MAX_TIMEOUT_MS 86400000u

struct console;

/* One operator (myrieye-ctl) connection to the master. */
struct cclient {
    struct conn c;
    struct console *cs;
    uint32_t events;
    struct file_route upload;
    struct file_route download;
    int reply_ready; /* a waiter finished; flushed after the waiter list walk */
    struct cclient *prev, *next;
};

struct router *console_router(struct console *cs);
struct cclient *console_client(struct console *cs, uint32_t id);
void console_wake(struct cclient *cl);
void console_upload_tick(struct console *cs, uint64_t now);

struct console *console_new(struct router *rt, int epfd);
void console_free(struct console *cs); /* closes every client */
/* In a freshly forked worker: closes the inherited client sockets without touching state. */
void console_close_fds(struct console *cs);
/* Accepts every pending client; their epoll data.ptr is their struct cclient. */
int console_accept(struct console *cs, int listen_fd);
/* Handles readiness for a client returned in epoll data.ptr. */
void console_on_event(struct console *cs, struct cclient *cl, uint32_t events);
/* 1 if ptr is a client of this console (for epoll dispatch in the master). */
int console_owns(const struct console *cs, const void *ptr);

/* Called by the router when a task reaches a final state: completes waiting exec requests. */
void console_task_final(struct console *cs, const struct task *t);

/* Opcode → handler for frames from ctl clients. ctx is the struct cclient. */
extern const struct my_handler console_handlers[];
extern const size_t console_handlers_len;

/* For handlers: queue a reply or an ERROR frame. */
int console_reply(struct cclient *cl, uint16_t op, uint32_t req_id, const struct my_buf *body);
void console_error(struct cclient *cl, uint32_t req_id, uint16_t code, const char *msg);

#endif
