#include "download.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "myrieye/crc32.h"
#include "myrieye/msg.h"
#include "myrieye/net.h"

int cmd_download(struct ctl *c, int argc, char **argv)
{
    uint32_t host;
    if (argc != 4 || ctl_parse_u32(argv[1], &host) < 0 || !argv[2][0] || !argv[3][0] ||
        strlen(argv[2]) >= MY_FILE_PATH_MAX || strlen(argv[3]) >= MY_FILE_PATH_MAX) {
        ctl_usage(stderr);
        return EXIT_USAGE;
    }
    struct my_file_download req = {.host_id = host, .action = MY_FILE_BEGIN};
    strncpy(req.path, argv[2], sizeof req.path - 1);
    struct my_buf b;
    my_buf_init(&b, MY_MAX_BODY);
    if (my_enc_file_download(&b, &req) < 0) {
        my_buf_free(&b);
        return EXIT_SERVER;
    }
    uint32_t id = ++c->req_id;
    if (my_send_frame(c->fd, MY_OP_FILE_DOWNLOAD, id, &b) < 0) {
        my_buf_free(&b);
        return EXIT_CONNECT;
    }
    my_buf_free(&b);
    struct my_hdr h;
    const uint8_t *body;
    int rc = ctl_recv(c, id, &h, &body);
    if (rc != EXIT_OK)
        return rc;
    struct my_file_download v;
    if (h.opcode == MY_OP_ERROR || my_dec_file_download(body, h.body_len, &v) < 0 ||
        v.action != MY_FILE_BEGIN)
        return ctl_bad_reply();
    char *tmp = malloc(strlen(argv[3]) + sizeof(".myrieye-XXXXXX"));
    if (!tmp)
        return EXIT_TASK;
    strcpy(tmp, argv[3]);
    char *slash = strrchr(tmp, '/');
    size_t n = slash ? (size_t)(slash - tmp) + 1 : 0;
    memmove(tmp + n, tmp + (slash ? n : 0), strlen(tmp) - (slash ? n : 0) + 1);
    memcpy(tmp + n, ".myrieye-XXXXXX", sizeof(".myrieye-XXXXXX"));
    int fd = mkstemp(tmp);
    if (fd < 0) {
        free(tmp);
        return EXIT_TASK;
    }
    uint64_t got = 0;
    uint32_t crc = 0;
    for (;;) {
        rc = ctl_recv(c, id, &h, &body);
        if (rc != EXIT_OK)
            break;
        if (h.opcode != MY_OP_FILE_DOWNLOAD || my_dec_file_download(body, h.body_len, &v) < 0) {
            rc = EXIT_SERVER;
            break;
        }
        if (v.action == MY_FILE_CHUNK) {
            if (v.offset != got || my_crc32(0, v.data, v.data_len) != v.crc32) {
                rc = EXIT_SERVER;
                break;
            }
            size_t off = 0;
            while (off < v.data_len) {
                ssize_t w = write(fd, v.data + off, v.data_len - off);
                if (w < 0 && errno == EINTR)
                    continue;
                if (w <= 0) {
                    rc = EXIT_TASK;
                    break;
                }
                off += (size_t)w;
            }
            if (rc != EXIT_OK)
                break;
            got += v.data_len;
            crc = my_crc32(crc, v.data, v.data_len);
        } else if (v.action == MY_FILE_FINISH) {
            if (got != v.size || crc != v.crc32) {
                rc = EXIT_SERVER;
                break;
            }
            if (fsync(fd) < 0 || close(fd) < 0 || rename(tmp, argv[3]) < 0) {
                rc = EXIT_TASK;
                break;
            }
            free(tmp);
            printf("Downloaded %" PRIu64 " bytes from host %u: %s\n", got, host, argv[2]);
            return EXIT_OK;
        } else {
            rc = EXIT_TASK;
            break;
        }
    }
    close(fd);
    unlink(tmp);
    free(tmp);
    return rc;
}
