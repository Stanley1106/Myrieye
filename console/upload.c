#include "upload.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cli.h"
#include "myrieye/net.h"

#include "myrieye/crc32.h"

static int parse_mode(const char *s, uint16_t *mode)
{
    if (!s || !*s || strlen(s) > 4)
        return -1;
    unsigned value = 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '7')
            return -1;
        value = (value << 3) | (unsigned)(*p - '0');
        if (value > 07777u)
            return -1;
    }
    *mode = (uint16_t)value;
    return 0;
}

int upload_scan_file(FILE *file, uint64_t *size, uint32_t *crc32)
{
    if (!file || !size || !crc32) {
        errno = EINVAL;
        return -1;
    }
    if (fseeko(file, 0, SEEK_SET) < 0)
        return -1;
    clearerr(file);

    uint8_t buf[MY_FILE_CHUNK_MAX];
    uint64_t total = 0;
    uint32_t crc = 0;
    for (;;) {
        errno = 0;
        size_t n = fread(buf, 1, sizeof buf, file);
        if (ferror(file)) {
            if (!errno)
                errno = EIO;
            return -1;
        }
        if (n > UINT64_MAX - total) {
            errno = EOVERFLOW;
            return -1;
        }
        total += n;
        crc = my_crc32(crc, buf, n);
        if (feof(file))
            break;
    }
    if (fseeko(file, 0, SEEK_SET) < 0)
        return -1;
    *size = total;
    *crc32 = crc;
    return 0;
}

int upload_call(struct ctl *c, const struct my_file_upload *request, struct my_file_result *result)
{
    struct my_buf req;
    my_buf_init(&req, MY_MAX_BODY);
    if (my_enc_file_upload(&req, request) < 0) {
        fprintf(stderr, "error: cannot encode upload request: %s\n", strerror(errno));
        my_buf_free(&req);
        return EXIT_USAGE;
    }
    struct my_hdr h;
    const uint8_t *body;
    int rc = ctl_call(c, MY_OP_FILE_UPLOAD, &req, &h, &body);
    my_buf_free(&req);
    if (rc != EXIT_OK)
        return rc;
    struct my_file_result reply;
    if (my_dec_file_result(body, h.body_len, &reply) < 0 || reply.host_id != request->host_id ||
        !reply.transfer_id || (request->transfer_id && reply.transfer_id != request->transfer_id))
        return ctl_bad_reply();
    if (reply.code) {
        fprintf(stderr, "error: upload: %s\n", my_err_name(reply.code));
        return EXIT_SERVER;
    }
    *result = reply;
    return EXIT_OK;
}

int cmd_upload(struct ctl *c, int argc, char **argv)
{
    uint32_t host_id;
    uint16_t mode = 0755;
    int path_arg = 2;
    if (argc == 6 && strcmp(argv[2], "--mode") == 0) {
        if (parse_mode(argv[3], &mode) < 0)
            goto usage;
        path_arg = 4;
    } else if (argc != 4) {
        goto usage;
    }
    if (ctl_parse_u32(argv[1], &host_id) < 0 || !argv[path_arg][0] || !argv[path_arg + 1][0] ||
        strlen(argv[path_arg + 1]) >= MY_FILE_PATH_MAX) {
    usage:
        ctl_usage(stderr);
        return EXIT_USAGE;
    }
    /* O_NONBLOCK lets us reject FIFOs without waiting for a writer. */
    int fd = open(argv[path_arg], O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        fprintf(stderr, "error: open %s: %s\n", argv[path_arg], strerror(errno));
        return EXIT_TASK;
    }
    struct stat st;
    if (fstat(fd, &st) < 0) {
        fprintf(stderr, "error: stat %s: %s\n", argv[path_arg], strerror(errno));
        close(fd);
        return EXIT_TASK;
    }
    if (!S_ISREG(st.st_mode)) {
        fprintf(stderr, "error: upload source must be a regular file\n");
        close(fd);
        return EXIT_TASK;
    }
    FILE *file = fdopen(fd, "rb");
    if (!file) {
        fprintf(stderr, "error: open stream: %s\n", strerror(errno));
        close(fd);
        return EXIT_TASK;
    }
    int rc = EXIT_TASK;
    uint64_t size;
    uint32_t crc;
    if (upload_scan_file(file, &size, &crc) < 0) {
        fprintf(stderr, "error: scan %s: %s\n", argv[path_arg], strerror(errno));
        goto out;
    }
    if (my_set_timeouts(c->fd, CTL_DEFAULT_TIMEOUT_MS + 5000, CTL_DEFAULT_TIMEOUT_MS) < 0) {
        fprintf(stderr, "error: set upload timeouts: %s\n", strerror(errno));
        rc = EXIT_CONNECT;
        goto out;
    }
    struct my_file_upload request = {.host_id = host_id,
                                     .action = MY_FILE_BEGIN,
                                     .size = size,
                                     .crc32 = crc,
                                     .mode = mode};
    memcpy(request.path, argv[path_arg + 1], strlen(argv[path_arg + 1]) + 1);
    struct my_file_result result;
    rc = upload_call(c, &request, &result);
    if (rc != EXIT_OK)
        goto out;
    request = (struct my_file_upload){
        .host_id = host_id, .transfer_id = result.transfer_id, .action = MY_FILE_CHUNK};
    uint8_t buf[MY_FILE_CHUNK_MAX];
    uint64_t sent = 0;
    uint32_t sent_crc = 0;
    for (;;) {
        errno = 0;
        size_t n = fread(buf, 1, sizeof buf, file);
        if (ferror(file)) {
            fprintf(stderr, "error: read %s: %s\n", argv[path_arg], strerror(errno ? errno : EIO));
            rc = EXIT_TASK;
            goto out;
        }
        if (n > size - sent) {
            fprintf(stderr, "error: source file grew during upload\n");
            rc = EXIT_TASK;
            goto out;
        }
        if (n) {
            request.offset = sent;
            request.data = buf;
            request.data_len = (uint32_t)n;
            request.crc32 = my_crc32(0, buf, n);
            rc = upload_call(c, &request, &result);
            if (rc != EXIT_OK)
                goto out;
            sent += n;
            sent_crc = my_crc32(sent_crc, buf, n);
        }
        if (feof(file))
            break;
    }
    if (sent != size || sent_crc != crc) {
        fprintf(stderr, "error: source file changed during upload\n");
        rc = EXIT_TASK;
        goto out;
    }
    /* Check local close errors before publishing the destination. */
    int close_rc = fclose(file);
    file = NULL;
    if (close_rc != 0) {
        fprintf(stderr, "error: close source: %s\n", strerror(errno));
        return EXIT_TASK;
    }
    request = (struct my_file_upload){
        .host_id = host_id, .transfer_id = result.transfer_id, .action = MY_FILE_FINISH};
    rc = upload_call(c, &request, &result);
    if (rc == EXIT_OK)
        printf("Uploaded %" PRIu64 " bytes to host %u: %s\n", size, host_id, argv[path_arg + 1]);
out:
    if (file)
        fclose(file);
    return rc;
}
