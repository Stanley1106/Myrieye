#include "../agent/file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "myrieye/crc32.h"
#include "t.h"

static void test_upload(void)
{
    char dir[] = "/tmp/myrieye-file-XXXXXX", path[256];
    T_ASSERT(mkdtemp(dir));
    snprintf(path, sizeof path, "%s/target", dir);
    struct file_upload *u = NULL;
    T_EQ_I(file_upload_begin(NULL, path, 0, 0, 0644), -1);
    T_EQ_I(errno, EINVAL);
    T_EQ_I(file_upload_begin(&u, NULL, 0, 0, 0644), -1);
    T_ASSERT(!u);
    T_EQ_I(file_upload_begin(&u, "", 0, 0, 0644), -1);
    T_EQ_I(file_upload_begin(&u, "/tmp/", 0, 0, 0644), -1);
    /* Relative paths would resolve against the agent's cwd ("/" under systemd). */
    T_EQ_I(file_upload_begin(&u, "a.sh", 0, 0, 0644), -1);
    T_EQ_I(errno, EINVAL);
    T_ASSERT(!u);
    T_EQ_I(file_upload_begin(&u, "tmp/a.sh", 0, 0, 0644), -1);
    T_EQ_I(errno, EINVAL);
    T_ASSERT(!u);
    const uint8_t data[] = {0, 1, 2, 255, 4};
    uint32_t crc = my_crc32(0, data, sizeof data);
    T_EQ_I(file_upload_begin(&u, path, sizeof data, crc, 0755), 0);
    struct stat st;
    T_EQ_I(fstat(u->fd, &st), 0);
    T_EQ_U(st.st_mode & 07777, 0755);
    T_ASSERT(fcntl(u->fd, F_GETFD) & FD_CLOEXEC);
    T_EQ_I(access(path, F_OK), -1);
    T_EQ_I(file_upload_write(u, 0, data, 2, my_crc32(0, data, 2)), 0);
    T_EQ_I(file_upload_write(u, 2, data + 2, 3, my_crc32(0, data + 2, 3)), 0);
    T_EQ_I(file_upload_finish(u), 0);
    T_EQ_I(file_upload_finish(u), -1);
    file_upload_free(u);
    FILE *f = fopen(path, "rb");
    T_ASSERT(f);
    uint8_t got[5];
    T_EQ_U(fread(got, 1, sizeof got, f), sizeof got);
    fclose(f);
    T_EQ_MEM(got, data, sizeof data);

    /* Every failure must leave the old destination intact and remove temp files. */
    for (int mode = 0; mode < 5; mode++) {
        T_EQ_I(file_upload_begin(&u, path, sizeof data, crc + (mode == 4), 0755), 0);
        char *temp = strdup(u->temp_path);
        T_ASSERT(temp);
        if (mode == 0)
            T_EQ_I(file_upload_write(u, 1, data, 5, crc), -1);
        else if (mode == 1)
            T_EQ_I(file_upload_write(u, 0, data, 6, crc), -1);
        else if (mode == 2)
            T_EQ_I(file_upload_write(u, 0, data, 5, crc + 1), -1);
        else if (mode == 3)
            T_EQ_I(file_upload_finish(u), -1);
        else {
            T_EQ_I(file_upload_write(u, 0, data, 5, crc), 0);
            T_EQ_I(file_upload_finish(u), -1);
        }
        T_ASSERT(u->failed);
        file_upload_free(u);
        T_EQ_I(access(temp, F_OK), -1);
        free(temp);
        f = fopen(path, "rb");
        T_ASSERT(f);
        T_EQ_U(fread(got, 1, sizeof got, f), sizeof got);
        fclose(f);
        T_EQ_MEM(got, data, sizeof data);
    }
    T_EQ_I(file_upload_begin(&u, path, 0, 0, 0755), 0);
    T_EQ_I(file_upload_finish(u), 0);
    file_upload_free(u);
    file_upload_free(NULL);
    T_EQ_I(unlink(path), 0);
    T_EQ_I(rmdir(dir), 0);
}

int main(void)
{
    T_RUN(test_upload);
    T_DONE();
}
