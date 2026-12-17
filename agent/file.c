#include "file.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/stat.h>

#include "myrieye/crc32.h"
#include "myrieye/msg.h"

int file_upload_begin(struct file_upload **out, const char *path, uint64_t size, uint32_t crc32,
                      uint16_t mode)
{
    if (!out) {
        errno = EINVAL;
        return -1;
    }
    *out = NULL;
    /* Only absolute paths: a relative one would resolve against the agent's cwd. */
    if (!path || path[0] != '/') {
        errno = EINVAL;
        return -1;
    }

    const char *slash = strrchr(path, '/');
    if (slash && !slash[1]) {
        errno = EINVAL;
        return -1;
    }
    size_t dir_len = slash ? (size_t)(slash - path) + 1 : 0;
    static const char suffix[] = ".myrieye-XXXXXX";
    if (dir_len > SIZE_MAX - sizeof suffix) {
        errno = ENAMETOOLONG;
        return -1;
    }

    struct file_upload *upload = calloc(1, sizeof *upload);
    if (!upload)
        return -1;
    upload->fd = -1;
    upload->size = size;
    upload->expected_crc32 = crc32;

    upload->path = strdup(path);
    if (!upload->path)
        goto fail;
    upload->temp_path = malloc(dir_len + sizeof suffix);
    if (!upload->temp_path)
        goto fail;
    memcpy(upload->temp_path, path, dir_len);
    memcpy(upload->temp_path + dir_len, suffix, sizeof suffix);

    /* Keep upload files out of commands launched by the agent's exec thread. */
    upload->fd = mkostemp(upload->temp_path, O_CLOEXEC);
    if (upload->fd < 0)
        goto fail;
    if (fchmod(upload->fd, mode & 07777u) < 0)
        goto fail;

    *out = upload;
    return 0;

fail:;
    int saved_errno = errno;
    if (upload->fd >= 0) {
        close(upload->fd);
        unlink(upload->temp_path);
    }
    free(upload->temp_path);
    free(upload->path);
    free(upload);
    errno = saved_errno;
    return -1;
}

static int sync_parent_dir(const char *path)
{
    const char *slash = strrchr(path, '/');
    size_t len = slash == path ? 1 : (size_t)(slash - path);
    char *dir = strndup(path, len);
    if (!dir)
        return -1;
    int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    free(dir);
    if (fd < 0)
        return -1;
    int rc = fsync(fd);
    int error = errno;
    close(fd);
    errno = error;
    return rc;
}

static int upload_fail(struct file_upload *upload, int error)
{
    if (upload && !upload->finished)
        upload->failed = 1;
    errno = error;
    return -1;
}

int file_upload_write(struct file_upload *upload, uint64_t offset, const uint8_t *data, size_t len,
                      uint32_t crc32)
{
    if (!upload || upload->failed || upload->finished || upload->fd < 0 || (!data && len) ||
        offset != upload->received || upload->received > upload->size)
        return upload_fail(upload, EINVAL);
    if (len > upload->size - upload->received)
        return upload_fail(upload, EFBIG);
    if (my_crc32(0, data, len) != crc32)
        return upload_fail(upload, EBADMSG);
    size_t done = 0;
    while (done < len) {
        size_t count = len - done;
        if (count > (size_t)SSIZE_MAX)
            count = (size_t)SSIZE_MAX;
        ssize_t n = write(upload->fd, data + done, count);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return upload_fail(upload, n < 0 ? errno : EIO);
        done += (size_t)n;
    }
    upload->crc32 = my_crc32(upload->crc32, data, len);
    upload->received += len;
    return 0;
}

int file_upload_finish(struct file_upload *upload)
{
    if (!upload || upload->failed || upload->finished || upload->fd < 0 ||
        upload->received != upload->size)
        return upload_fail(upload, EINVAL);
    if (upload->crc32 != upload->expected_crc32)
        return upload_fail(upload, EBADMSG);
    int fd = upload->fd;
    upload->fd = -1;
    /* Flush the data before publishing so a crash cannot leave an empty target. */
    if (fsync(fd) < 0) {
        int error = errno;
        close(fd);
        return upload_fail(upload, error);
    }
    if (close(fd) < 0)
        return upload_fail(upload, errno);
    if (rename(upload->temp_path, upload->path) < 0)
        return upload_fail(upload, errno);
    upload->finished = 1;
    /* The new file is in place; flush the directory so the rename survives a crash. */
    return sync_parent_dir(upload->path);
}

void file_upload_free(struct file_upload *upload)
{
    if (!upload)
        return;
    int saved_errno = errno;
    if (upload->fd >= 0)
        close(upload->fd);
    if (!upload->finished && upload->temp_path)
        unlink(upload->temp_path);
    free(upload->path);
    free(upload->temp_path);
    free(upload);
    errno = saved_errno;
}

int file_download_begin(struct file_download **out, const char *path)
{
    if (!out || !path || path[0] != '/') {
        errno = EINVAL;
        return -1;
    }
    *out = NULL;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    struct stat st;
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
        int e = errno ? errno : EINVAL;
        close(fd);
        errno = e;
        return -1;
    }
    struct file_download *d = calloc(1, sizeof *d);
    if (!d) {
        close(fd);
        return -1;
    }
    d->fd = fd;
    d->size = (uint64_t)st.st_size;
    uint8_t buf[MY_FILE_CHUNK_MAX];
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0)
        d->crc32 = my_crc32(d->crc32, buf, (size_t)n);
    if (n < 0 || lseek(fd, 0, SEEK_SET) < 0) {
        int e = errno;
        close(fd);
        free(d);
        errno = e;
        return -1;
    }
    *out = d;
    return 0;
}

int file_download_read(struct file_download *d, uint8_t *buf, size_t cap, size_t *n,
                       uint64_t *offset, uint32_t *crc32)
{
    if (!d || d->fd < 0 || !buf || !n || !offset || !crc32 || cap > MY_FILE_CHUNK_MAX) {
        errno = EINVAL;
        return -1;
    }
    ssize_t got;
    do
        got = read(d->fd, buf, cap);
    while (got < 0 && errno == EINTR);
    if (got < 0)
        return -1;
    *offset = d->offset;
    *n = (size_t)got;
    *crc32 = my_crc32(0, buf, *n);
    d->offset += *n;
    return 0;
}

void file_download_free(struct file_download *d)
{
    if (!d)
        return;
    int e = errno;
    if (d->fd >= 0)
        close(d->fd);
    free(d);
    errno = e;
}
