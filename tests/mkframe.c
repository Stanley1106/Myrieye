/* Test helper: writes one agent frame to stdout.
 * usage: mkframe hello|heartbeat <req_id> <token> <machine_id> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "myrieye/msg.h"
#include "myrieye/net.h"

int main(int argc, char **argv)
{
    if (argc != 5) {
        fprintf(stderr, "usage: mkframe hello|heartbeat <req_id> <token> <machine_id>\n");
        return 2;
    }
    struct my_buf body, frame;
    uint16_t op;
    my_buf_init(&body, MY_MAX_BODY);
    my_buf_init(&frame, MY_HDR_LEN + MY_MAX_BODY);
    if (strcmp(argv[1], "hello") == 0) {
        struct my_hello h;
        memset(&h, 0, sizeof h);
        snprintf(h.token, sizeof h.token, "%s", argv[3]);
        snprintf(h.machine_id, sizeof h.machine_id, "%s", argv[4]);
        snprintf(h.hostname, sizeof h.hostname, "%s", argv[4]);
        snprintf(h.os, sizeof h.os, "Linux");
        snprintf(h.version, sizeof h.version, "test");
        op = MY_OP_HELLO;
        my_enc_hello(&body, &h);
    } else if (strcmp(argv[1], "heartbeat") == 0) {
        struct my_metrics m = {100, 200, 300, 42};
        op = MY_OP_HEARTBEAT;
        my_enc_metrics(&body, &m);
    } else {
        fprintf(stderr, "mkframe: unknown op %s\n", argv[1]);
        return 2;
    }
    if (my_frame_encode(&frame, op, 0, (uint32_t)strtoul(argv[2], NULL, 10), my_buf_ptr(&body),
                        (uint32_t)body.len) < 0 ||
        my_write_full(1, my_buf_ptr(&frame), frame.len) < 0)
        return 1;
    my_buf_free(&body);
    my_buf_free(&frame);
    return 0;
}
