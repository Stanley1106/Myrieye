#ifndef MYRIEYE_AGENT_FILE_H
#define MYRIEYE_AGENT_FILE_H

#include <stddef.h>
#include <stdint.h>

/* Receiver state, owned by one upload in one server session.
 * The caller serializes access and frees it when that session ends.
 * Initialize through file_upload_begin; callers must not modify fields. */
struct file_upload {
    int fd;                  /* temporary file descriptor; -1 when closed */
    char *path;              /* owned destination path */
    char *temp_path;         /* owned temporary path in the destination directory */
    uint64_t size;           /* expected whole-file size in bytes */
    uint64_t received;       /* bytes accepted; next required chunk offset */
    uint32_t expected_crc32; /* expected whole-file checksum */
    uint32_t crc32;          /* running my_crc32 checksum, initialized to 0 */
    int finished;            /* destination published; cleanup must preserve it */
    int failed;              /* upload must be aborted; reject writes and finish */
};

/* Start a chunked upload to path using a temporary file in the destination
 * directory. Copy path; do not modify the destination until finish succeeds.
 * size and crc32 describe the complete file, including an empty file. mode is
 * masked to 07777 and applied to the temporary file before publication.
 * On success, *out owns the state; on failure, *out is NULL. */
int file_upload_begin(struct file_upload **out, const char *path, uint64_t size, uint32_t crc32,
                      uint16_t mode);

/* Validate the chunk CRC32, then append it. offset must equal the number of
 * bytes already accepted, and len must not exceed the remaining file size.
 * data is borrowed only for this call. After failure, abort with free. */
int file_upload_write(struct file_upload *upload, uint64_t offset, const uint8_t *data, size_t len,
                      uint32_t crc32);

/* Verify the received size and whole-file CRC32, close the temporary file,
 * then atomically rename it to the destination (replacing an existing file).
 * The file is fsynced before the rename and its directory after it; if only the
 * directory fsync fails, the destination is already replaced but -1 is returned.
 * The state remains owned by the caller on both success and failure. */
int file_upload_finish(struct file_upload *upload);

/* Release state and remove any unfinished temporary file. Accepts NULL.
 * A successfully published destination is preserved. */
void file_upload_free(struct file_upload *upload);

struct file_download {
    int fd;
    uint64_t size, offset;
    uint32_t crc32;
};
int file_download_begin(struct file_download **out, const char *path);
int file_download_read(struct file_download *d, uint8_t *buf, size_t cap, size_t *n,
                       uint64_t *offset, uint32_t *crc32);
void file_download_free(struct file_download *d);

/* All int functions return 0 on success, or -1 with errno set on failure.
 * Wire decoding and replies belong in an agent_rx adapter in agent.c; that
 * adapter owns this state and calls free on disconnect or cancellation. */

#endif
