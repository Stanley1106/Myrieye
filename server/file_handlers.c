#include "file_handlers.h"

#include <errno.h>
#include <string.h>

#include "console.h"
#include "ipc.h"
#include "myrieye/clock.h"
#include "myrieye/msg.h"
#include "worker.h"

#define UPLOAD_TIMEOUT_MS 30000

/* Never reuse a request token during this master lifetime. */
static uint32_t next_route_id;

static int route_upload(struct cclient *cl, const struct my_file_upload *v, uint32_t req_id)
{
    struct router *rt = console_router(cl->cs);
    struct my_buf b;
    my_buf_init(&b, 37008);
    struct my_wr w = {&b, 0};
    my_wr_u32(&w, cl->upload.gen);
    int rc = -1;
    if (!w.err && my_enc_file_upload(&b, v) == 0)
        rc = ipc_queue(&rt->out[cl->upload.owner], MY_OP_ROUTE_UPLOAD, req_id, &b);
    my_buf_free(&b);
    return rc;
}

void file_upload_disconnect(struct cclient *cl)
{
    if (!cl->upload.active)
        return;
    struct my_file_upload v = {
        .host_id = cl->upload.host_id, .transfer_id = cl->c.id, .action = MY_FILE_CANCEL};
    /* Best effort: worker failure also closes the agent session and its upload. */
    route_upload(cl, &v, 0);
    memset(&cl->upload, 0, sizeof cl->upload);
}

int file_on_upload(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    struct cclient *cl = ctx;
    struct my_file_upload v;
    if (my_dec_file_upload(body, h->body_len, &v) < 0 || !v.host_id ||
        (v.action == MY_FILE_BEGIN && (!v.path[0] || v.data_len || v.offset)) ||
        (v.action != MY_FILE_BEGIN && (v.path[0] || v.size)) ||
        (v.action != MY_FILE_CHUNK && v.data_len)) {
        console_error(cl, h->req_id, MY_ERR_BAD_REQUEST, "invalid upload request");
        return 0;
    }
    if (cl->upload.pending) {
        console_error(cl, h->req_id, MY_ERR_FULL, "wait for the upload reply");
        return 0;
    }
    if (v.action == MY_FILE_BEGIN) {
        if (cl->upload.active) {
            console_error(cl, h->req_id, MY_ERR_FULL, "upload already active");
            return 0;
        }
        struct my_host_info host;
        int16_t owner;
        uint32_t gen;
        struct router *rt = console_router(cl->cs);
        if (reg_lookup(rt->reg, v.host_id, &host, &owner, &gen) < 0 || !host.online || owner < 0 ||
            owner >= SRV_MAX_WORKERS) {
            console_error(cl, h->req_id, MY_ERR_NO_HOST, "upload host is offline");
            return 0;
        }
        cl->upload =
            (struct file_route){.host_id = v.host_id, .gen = gen, .owner = owner, .active = 1};
    } else if (!cl->upload.active || cl->upload.host_id != v.host_id) {
        console_error(cl, h->req_id, MY_ERR_BAD_REQUEST, "no matching upload");
        return 0;
    }
    v.transfer_id = cl->c.id; /* Never trust client-supplied routing identifiers. */
    if (next_route_id == UINT32_MAX) {
        file_upload_disconnect(cl);
        console_error(cl, h->req_id, MY_ERR_FULL, "upload request IDs exhausted");
        return 0;
    }
    cl->upload.route_id = ++next_route_id;
    if (route_upload(cl, &v, cl->upload.route_id) < 0) {
        file_upload_disconnect(cl);
        console_error(cl, h->req_id, MY_ERR_INTERNAL, "cannot route upload");
        return 0;
    }
    cl->upload.pending = 1;
    cl->upload.req_id = h->req_id;
    cl->upload.action = v.action;
    cl->upload.deadline_ms = my_now_ms() + UPLOAD_TIMEOUT_MS;
    return 0;
}

static int route_download(struct cclient *cl, const struct my_file_download *v, uint32_t req_id)
{
    struct router *rt = console_router(cl->cs);
    struct my_buf b;
    my_buf_init(&b, 37008);
    struct my_wr w = {&b, 0};
    my_wr_u32(&w, cl->download.gen);
    int rc = -1;
    if (!w.err && my_enc_file_download(&b, v) == 0)
        rc = ipc_queue(&rt->out[cl->download.owner], MY_OP_ROUTE_DOWNLOAD, req_id, &b);
    my_buf_free(&b);
    return rc;
}

void file_download_disconnect(struct cclient *cl)
{
    if (!cl->download.active)
        return;
    struct my_file_download v = {
        .host_id = cl->download.host_id, .transfer_id = cl->c.id, .action = MY_FILE_CANCEL};
    route_download(cl, &v, 0);
    memset(&cl->download, 0, sizeof cl->download);
}

int file_on_download(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    struct cclient *cl = ctx;
    struct my_file_download v;
    if (my_dec_file_download(body, h->body_len, &v) < 0 || v.action != MY_FILE_BEGIN ||
        !v.host_id || !v.path[0] || v.data_len || v.offset) {
        console_error(cl, h->req_id, MY_ERR_BAD_REQUEST, "invalid download request");
        return 0;
    }
    if (cl->download.active) {
        console_error(cl, h->req_id, MY_ERR_FULL, "download already active");
        return 0;
    }
    struct my_host_info host;
    int16_t owner;
    uint32_t gen;
    struct router *rt = console_router(cl->cs);
    if (reg_lookup(rt->reg, v.host_id, &host, &owner, &gen) < 0 || !host.online || owner < 0 ||
        owner >= SRV_MAX_WORKERS) {
        console_error(cl, h->req_id, MY_ERR_NO_HOST, "download host is offline");
        return 0;
    }
    cl->download = (struct file_route){.host_id = v.host_id,
                                       .gen = gen,
                                       .owner = owner,
                                       .active = 1,
                                       .pending = 1,
                                       .req_id = h->req_id};
    v.transfer_id = cl->c.id;
    cl->download.route_id = ++next_route_id;
    if (route_download(cl, &v, cl->download.route_id) < 0) {
        memset(&cl->download, 0, sizeof cl->download);
        console_error(cl, h->req_id, MY_ERR_INTERNAL, "cannot route download");
    }
    return 0;
}

int file_on_download_result(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    struct wconn *wc = ctx;
    struct my_file_download v;
    if (my_dec_file_download(body, h->body_len, &v) < 0 || v.host_id != wc->host_id) {
        wconn_error(wc, h->req_id, MY_ERR_PROTOCOL, "invalid download result", 1);
        return 0;
    }
    struct my_buf b;
    my_buf_init(&b, 37008);
    struct my_wr w = {&b, 0};
    my_wr_u32(&w, wc->gen);
    int rc = -1;
    if (!w.err && my_enc_file_download(&b, &v) == 0)
        rc = ipc_send(wc->w->ipc_fd, MY_OP_ROUTE_DOWNLOAD_RESULT, h->req_id, &b);
    my_buf_free(&b);
    return rc;
}

void file_download_result(struct console *cs, int worker, const struct my_hdr *h,
                          const uint8_t *body)
{
    struct my_rd r;
    my_rd_init(&r, body, h->body_len);
    uint32_t gen = my_rd_u32(&r);
    struct my_file_download v;
    if (!my_rd_ok(&r) || my_dec_file_download(body + 4, h->body_len - 4, &v) < 0)
        return;
    struct cclient *cl = console_client(cs, v.transfer_id);
    if (!cl || !cl->download.active || cl->download.owner != worker || cl->download.gen != gen ||
        cl->download.route_id != h->req_id)
        return;
    struct my_buf b;
    my_buf_init(&b, MY_MAX_BODY);
    if (my_enc_file_download(&b, &v) == 0)
        console_reply(cl, MY_OP_FILE_DOWNLOAD | MY_OP_RESPONSE, cl->download.req_id, &b);
    my_buf_free(&b);
    if (v.action == MY_FILE_FINISH || v.action == MY_FILE_CANCEL)
        memset(&cl->download, 0, sizeof cl->download);
    console_wake(cl);
}

int file_on_upload_result(void *ctx, const struct my_hdr *h, const uint8_t *body)
{
    struct wconn *wc = ctx;
    struct my_file_result v;
    if (my_dec_file_result(body, h->body_len, &v) < 0 || v.host_id != wc->host_id) {
        wconn_error(wc, h->req_id, MY_ERR_PROTOCOL, "invalid upload result", 1);
        return 0;
    }
    struct my_buf b;
    my_buf_init(&b, 40);
    struct my_wr w = {&b, 0};
    my_wr_u32(&w, wc->gen);
    int rc = -1;
    if (!w.err && my_enc_file_result(&b, &v) == 0)
        rc = ipc_send(wc->w->ipc_fd, MY_OP_ROUTE_UPLOAD_RESULT, h->req_id, &b);
    my_buf_free(&b);
    return rc;
}

void file_upload_result(struct console *cs, int worker, const struct my_hdr *h, const uint8_t *body)
{
    struct my_rd r;
    my_rd_init(&r, body, h->body_len);
    uint32_t gen = my_rd_u32(&r);
    struct my_file_result v;
    if (!my_rd_ok(&r) || my_dec_file_result(body + 4, h->body_len - 4, &v) < 0)
        return;
    struct cclient *cl = console_client(cs, v.transfer_id);
    if (!cl || !cl->upload.pending || cl->upload.owner != worker ||
        cl->upload.host_id != v.host_id || cl->upload.gen != gen ||
        cl->upload.route_id != h->req_id)
        return;
    struct my_buf b;
    my_buf_init(&b, 32);
    if (my_enc_file_result(&b, &v) == 0)
        console_reply(cl, MY_OP_FILE_UPLOAD_RESULT, cl->upload.req_id, &b);
    else
        cl->c.closing = 1;
    my_buf_free(&b);
    cl->upload.pending = 0;
    if (v.code || cl->upload.action == MY_FILE_FINISH || cl->upload.action == MY_FILE_CANCEL)
        memset(&cl->upload, 0, sizeof cl->upload);
    else
        cl->upload.deadline_ms = my_now_ms() + UPLOAD_TIMEOUT_MS;
    console_wake(cl);
}

void file_upload_tick(struct cclient *cl, uint64_t now)
{
    if (!cl->upload.active || now < cl->upload.deadline_ms)
        return;
    if (cl->upload.pending)
        console_error(cl, cl->upload.req_id, MY_ERR_TIMEOUT, "upload timed out");
    file_upload_disconnect(cl);
    console_wake(cl);
}
