#include "../console/upload.h"

#include <errno.h>
#include <unistd.h>

#include "myrieye/crc32.h"
#include "t.h"

static void test_scan(void)
{
    FILE *f = tmpfile();
    T_ASSERT(f);
    uint64_t size = 99;
    uint32_t crc = 99;
    T_EQ_I(upload_scan_file(f, &size, &crc), 0);
    T_EQ_U(size, 0);
    T_EQ_U(crc, 0);
    T_EQ_U(fwrite("123456789", 1, 9, f), 9);
    T_EQ_I(upload_scan_file(f, &size, &crc), 0);
    T_EQ_U(size, 9);
    T_EQ_U(crc, 0xcbf43926);
    T_EQ_I(ftello(f), 0);
    T_EQ_I(fgetc(f), '1');
    T_EQ_I(upload_scan_file(f, &size, &crc), 0);
    T_EQ_U(size, 9);
    T_EQ_U(crc, 0xcbf43926);
    T_EQ_I(ftello(f), 0);
    fclose(f);

    f = tmpfile();
    T_ASSERT(f);
    uint8_t data[MY_FILE_CHUNK_MAX + 17];
    for (size_t i = 0; i < sizeof data; i++)
        data[i] = (uint8_t)i;
    T_EQ_U(fwrite(data, 1, sizeof data, f), sizeof data);
    T_EQ_I(upload_scan_file(f, &size, &crc), 0);
    T_EQ_U(size, sizeof data);
    T_EQ_U(crc, my_crc32(0, data, sizeof data));
    T_EQ_I(ftello(f), 0);
    fclose(f);
}

static ssize_t fail_read(void *cookie, char *buf, size_t size)
{
    (void)cookie;
    (void)buf;
    (void)size;
    errno = EIO;
    return -1;
}

static int allow_seek(void *cookie, off64_t *offset, int whence)
{
    (void)cookie;
    (void)whence;
    *offset = 0;
    return 0;
}

static void test_scan_errors(void)
{
    uint64_t size = 99;
    uint32_t crc = 88;
    FILE *f = tmpfile();
    T_ASSERT(f);
    T_EQ_I(upload_scan_file(NULL, &size, &crc), -1);
    T_EQ_I(errno, EINVAL);
    T_EQ_I(upload_scan_file(f, NULL, &crc), -1);
    T_EQ_I(errno, EINVAL);
    T_EQ_I(upload_scan_file(f, &size, NULL), -1);
    T_EQ_I(errno, EINVAL);
    fclose(f);
    f = fopencookie(NULL, "r", (cookie_io_functions_t){.read = fail_read, .seek = allow_seek});
    T_ASSERT(f);
    T_EQ_I(upload_scan_file(f, &size, &crc), -1);
    T_EQ_I(errno, EIO);
    T_EQ_U(size, 99);
    T_EQ_U(crc, 88);
    fclose(f);

    int pipes[2];
    T_EQ_I(pipe(pipes), 0);
    close(pipes[1]);
    f = fdopen(pipes[0], "r");
    T_ASSERT(f);
    T_EQ_I(upload_scan_file(f, &size, &crc), -1);
    T_EQ_I(errno, ESPIPE);
    T_EQ_U(size, 99);
    T_EQ_U(crc, 88);
    fclose(f);
}

int main(void)
{
    T_RUN(test_scan);
    T_RUN(test_scan_errors);
    T_DONE();
}
