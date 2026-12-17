#ifndef MYRIEYE_SERVER_FILE_HANDLERS_H
#define MYRIEYE_SERVER_FILE_HANDLERS_H

#include <stdint.h>

#include "myrieye/proto.h"

struct console;
struct cclient;

struct file_route {
    uint32_t host_id, gen, req_id, route_id;
    int16_t owner;
    uint8_t action;
    int active, pending;
    uint64_t deadline_ms;
};

void file_upload_disconnect(struct cclient *cl);
void file_download_disconnect(struct cclient *cl);
void file_upload_tick(struct cclient *cl, uint64_t now);
int file_on_download(void *ctx, const struct my_hdr *h, const uint8_t *body);
int file_on_download_result(void *ctx, const struct my_hdr *h, const uint8_t *body);
void file_download_result(struct console *cs, int worker, const struct my_hdr *h,
                          const uint8_t *body);
void file_upload_result(struct console *cs, int worker, const struct my_hdr *h,
                        const uint8_t *body);

/* File-transfer requests use 0x0300-0x03FF; responses set bit 15.
 * Body definitions and codecs belong in myrieye/msg.h and lib/msg.c.
 * Handlers are registered in the console and worker dispatch tables. */

/* Upload requests from ctl clients. Register in console_handlers; ctx is a
 * struct cclient *. Forward validated requests through the master/worker IPC. */
int file_on_upload(void *ctx, const struct my_hdr *h, const uint8_t *body);

/* Upload replies from agents. Register in agent_handlers; ctx is a
 * struct wconn *. Route the result back to the requesting master. */
int file_on_upload_result(void *ctx, const struct my_hdr *h, const uint8_t *body);

/* Handlers return 0 after handling a frame (including a reported transfer
 * error), or -1 with errno set when the connection must close. The body is
 * borrowed for the duration of the call; validate lengths before copying. */

#endif
