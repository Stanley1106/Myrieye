/* Integration peer for the upload protocol; no CLI upload command is required. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "myrieye/crc32.h"
#include "myrieye/msg.h"
#include "myrieye/net.h"

static void call(int fd, struct my_file_upload *v, uint16_t expected)
{
    static uint32_t req_id;
    struct my_buf b, rx;
    my_buf_init(&b, MY_MAX_BODY);
    my_buf_init(&rx, MY_MAX_BODY + MY_HDR_LEN);
    assert(my_enc_file_upload(&b, v) == 0);
    assert(my_send_frame(fd, MY_OP_FILE_UPLOAD, ++req_id, &b) == 0);
    struct my_hdr h;
    const uint8_t *body;
    assert(my_recv_frame(fd, &rx, &h, &body) == 1);
    assert(h.req_id == req_id);
    if (h.opcode == MY_OP_ERROR) {
        struct my_error e;
        assert(my_dec_error(body, h.body_len, &e) == 0);
        assert(expected && e.code == expected);
    } else {
        struct my_file_result result;
        assert(h.opcode == MY_OP_FILE_UPLOAD_RESULT);
        assert(my_dec_file_result(body, h.body_len, &result) == 0);
        assert(result.host_id == v->host_id && result.code == expected);
    }
    my_buf_free(&rx);
    my_buf_free(&b);
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    int fd = my_unix_connect(argv[1]);
    assert(fd >= 0 && my_set_timeouts(fd, 5000, 5000) == 0);
    uint8_t data[MY_FILE_CHUNK_MAX + 17];
    for (size_t i = 0; i < sizeof data; i++)
        data[i] = (uint8_t)i;
    struct my_file_upload v = {.host_id = 1,
                               .action = MY_FILE_BEGIN,
                               .size = sizeof data,
                               .crc32 = my_crc32(0, data, sizeof data),
                               .mode = 0755};
    snprintf(v.path, sizeof v.path, "%s/upload.bin", argv[2]);
    char target[MY_FILE_PATH_MAX];
    snprintf(target, sizeof target, "%s", v.path);
    call(fd, &v, 0);
    /* A second client cannot steal or overwrite an active upload. */
    int other = my_unix_connect(argv[1]);
    assert(other >= 0 && my_set_timeouts(other, 5000, 5000) == 0);
    call(other, &v, MY_ERR_FULL);
    close(other);
    v = (struct my_file_upload){.host_id = 1,
                                .action = MY_FILE_CHUNK,
                                .data = data,
                                .data_len = MY_FILE_CHUNK_MAX,
                                .crc32 = my_crc32(0, data, MY_FILE_CHUNK_MAX)};
    call(fd, &v, 0);
    v.offset = MY_FILE_CHUNK_MAX;
    v.data += MY_FILE_CHUNK_MAX;
    v.data_len = 17;
    v.crc32 = my_crc32(0, v.data, v.data_len);
    call(fd, &v, 0);
    v = (struct my_file_upload){.host_id = 1, .action = MY_FILE_FINISH};
    call(fd, &v, 0);
    FILE *f = fopen(target, "rb");
    assert(f);
    uint8_t got[sizeof data];
    assert(fread(got, 1, sizeof got, f) == sizeof got);
    assert(memcmp(got, data, sizeof data) == 0 && fclose(f) == 0);
    struct stat st;
    assert(stat(target, &st) == 0 && (st.st_mode & 07777) == 0755);

    /* A bad chunk must preserve the previously published destination. */
    v = (struct my_file_upload){.host_id = 1, .action = MY_FILE_BEGIN, .size = 1};
    snprintf(v.path, sizeof v.path, "%s", target);
    call(fd, &v, 0);
    v = (struct my_file_upload){
        .host_id = 1, .action = MY_FILE_CHUNK, .data = data, .data_len = 1, .crc32 = 123};
    call(fd, &v, MY_ERR_BAD_REQUEST);
    f = fopen(target, "rb");
    assert(f && fread(got, 1, sizeof got, f) == sizeof got);
    assert(memcmp(got, data, sizeof data) == 0 && fclose(f) == 0);

    /* Empty upload, explicit cancellation, and disconnect cleanup. */
    v = (struct my_file_upload){.host_id = 1, .action = MY_FILE_BEGIN};
    snprintf(v.path, sizeof v.path, "%s/empty", argv[2]);
    call(fd, &v, 0);
    v = (struct my_file_upload){.host_id = 1, .action = MY_FILE_FINISH};
    call(fd, &v, 0);
    v = (struct my_file_upload){.host_id = 1, .action = MY_FILE_BEGIN, .size = 1};
    snprintf(v.path, sizeof v.path, "%s/cancelled", argv[2]);
    call(fd, &v, 0);
    v = (struct my_file_upload){.host_id = 1, .action = MY_FILE_CANCEL};
    call(fd, &v, 0);
    v = (struct my_file_upload){.host_id = 1, .action = MY_FILE_BEGIN, .size = 1};
    snprintf(v.path, sizeof v.path, "%s/disconnected", argv[2]);
    call(fd, &v, 0);
    close(fd);
    puts("upload integration peer passed");
    return 0;
}
