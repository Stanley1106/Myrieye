#ifndef MYRIEYE_CONSOLE_UPLOAD_H
#define MYRIEYE_CONSOLE_UPLOAD_H

#include <stdint.h>
#include <stdio.h>

#include "myrieye/msg.h"

struct ctl; /* CLI connection state, defined in cli.h. */

/* Scan a seekable binary stream from its beginning to compute the complete file
 * size and CRC32, then rewind it for upload. The caller owns and closes file.
 * Return 0 on success or -1 with errno set; outputs are valid only on success. */
int upload_scan_file(FILE *file, uint64_t *size, uint32_t *crc32);

/* Encode one FILE_UPLOAD operation, send it through c, and wait for its reply.
 * Validate the reply opcode, request ID, host ID and result code. Report server
 * ERROR frames and nonzero result codes. Return an EXIT_* code from cli.h;
 * result is valid only on EXIT_OK. Request data is borrowed during the call. */
int upload_call(struct ctl *c, const struct my_file_upload *request, struct my_file_result *result);

/* upload <host_id> <local_path> <remote_path>; argv[0] is "upload", argc is 4.
 * Validate arguments, scan the local file, then send BEGIN, sequential CHUNKs
 * and FINISH on the same connection, waiting for each reply. Close the local
 * file on every exit. Return a CLI EXIT_* code. main closes the connection on
 * return, which cancels any unfinished upload. */
int cmd_upload(struct ctl *c, int argc, char **argv);

#endif
