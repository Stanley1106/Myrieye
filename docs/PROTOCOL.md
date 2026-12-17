# Myrieye wire protocol

Every message between agent and server, ctl and master, and master and worker is one
**frame**: a fixed 20-byte header followed by a body. The same codec
(`include/myrieye/proto.h`) is used on all three links. HTTP and WebSocket are not used. On the external agent↔worker link, the entire frame is carried inside mandatory TLS 1.3 records. The local Unix socket and SEQPACKET links retain their original framing. See [SECURITY.md](SECURITY.md).

## Header

All integers are big-endian.

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 2 | magic | `0x4D59` ("MY") |
| 2 | 1 | version | `1` |
| 3 | 1 | flags | bit 0 reserved; TLS protects the entire frame and the sender sets flags to 0 |
| 4 | 2 | opcode | see the table below; bit 15 set = response |
| 6 | 2 | reserved | must be 0 |
| 8 | 4 | req_id | chosen by the requester, echoed in the response |
| 12 | 4 | body_len | bytes after the header |
| 16 | 4 | crc32 | see below |

### Integrity check

CRC32 remains a framing/error check, not a cryptographic authentication mechanism. TLS provides the cryptographic integrity check on the external link.

`crc32` is IEEE CRC-32 (the zlib polynomial, check value `0xCBF43926` for `"123456789"`)
over the 20 header bytes **with the crc32 field set to zero**, followed by the body.

### Validation

A receiver validates the header as soon as 20 bytes have arrived, before waiting for the
body:

1. magic, version and reserved must match, otherwise the connection is closed;
2. `body_len` must not exceed `min(1 MiB, max_body(opcode))`, otherwise the connection is
   closed at once (a peer cannot make the server buffer a large body);
3. once the body is complete, the CRC must match, otherwise the connection is closed.

## Body encoding

Bodies are written field by field with `my_wr_*` and read with `my_rd_*`. Structs are never
copied to the wire.

| Type | Encoding |
|---|---|
| `u8` `u16` `u32` `u64` | big-endian; `i32` travels as `u32` (two's complement) |
| `str` | `u16` length, then the bytes, no NUL; readers reject lengths that do not fit the field and embedded NULs |
| `bytes` | `u32` length, then the bytes |

Decoders reject a body that ends early or holds a bad string; bytes after the last known
field are ignored, so a field can be appended later without breaking older readers. A decode
error on an agent connection is answered with `ERROR PROTOCOL` and the connection is closed.

Records used by several messages:

- **metrics**: `u16 cpu_pm, u16 mem_pm, u16 disk_pm, u64 uptime_s` (per mille: 123 = 12.3 %)
- **host_info**: `u32 host_id, u8 online, str machine_id, str hostname, str os, str ip,
  metrics, u64 connected_wall_ms, u64 last_seen_wall_ms, u16 queued`
- **exec**: `u32 task_id, u32 timeout_ms, str command`
- **exec_result**: `u32 task_id, i32 exit_code, u8 flags, u32 duration_ms, bytes output`
  (flags: `0x01` truncated at 64 KiB, `0x02` timed out; exit_code is `128 + signal` for a
  killed command and `-1` on timeout)
- **task_info**: `u32 task_id, u32 host_id, str hostname, u8 state, u16 fail_code,
  i32 exit_code, u8 flags, u64 created_wall_ms, u64 finished_wall_ms, u32 duration_ms,
  str command, bytes output`
- **page_req**: `u32 offset, u32 filter_host_id` (0 = all hosts)
- **list**: `u32 total, u32 n`, then `n` records

## Opcodes

`MY_OPCODES` in `include/myrieye/proto.h` is the single source of truth: names, values and
the maximum body size of each opcode come from that one table.

### Agent ↔ worker (TLS 1.3 over TCP)

| Opcode | Name | Max body | Body |
|---|---|---|---|
| `0x0001` | HELLO | 512 | `str token, str machine_id, str hostname, str os, str version` |
| `0x8001` | HELLO_ACK | 16 | `u32 host_id, u32 hb_interval_ms` |
| `0x0002` | HEARTBEAT | 64 | metrics |
| `0x8002` | HEARTBEAT_ACK | 0 | — |
| `0x0003` | EXEC | 4200 | exec (server → agent; `req_id` = task id) |
| `0x8003` | EXEC_RESULT | 65600 | exec_result (agent → server) |

TLS must complete before any application frame. The agent verifies the server certificate and DNS/IP name before sending HELLO. HELLO must be the first frame; anything else first is answered with `ERROR PROTOCOL` and a close. The original token field now carries the 48-character per-host key from the registry; the key must match machine_id. Wrong, unknown, or mismatched credentials get `ERROR AUTH` and a close. A peer that sends no HELLO within 5 s is
closed. After HELLO_ACK the agent sends HEARTBEAT every `hb_interval_ms`; a connection
silent for 3 intervals is closed and the host goes offline.

### ctl ↔ master (Unix domain socket)

| Opcode | Name | Max body | Body |
|---|---|---|---|
| `0x0101` | CTL_HOSTS | 8 | page_req (`filter_host_id` unused) |
| `0x8101` | CTL_HOSTS_RESP | 1 MiB | list of host_info (at most 1024 per page) |
| `0x0102` | CTL_EXEC | 20584 | `u32 timeout_ms, u8 wait, u8 all, u32 n, n × u32 host_id, str command` |
| `0x8102` | CTL_EXEC_RESP | 1 MiB | list of task_info; output only for a single-host request with `wait`; for several hosts the command is cut to 80 bytes |
| `0x0103` | CTL_STATS | 0 | — |
| `0x8103` | CTL_STATS_RESP | 128 | 9 × `u64`: total_frames, hellos, heartbeats, execs, active_conns, hosts_known, hosts_online, tasks_queued, tasks_running |
| `0x0104` | CTL_TASKS | 12 | page_req |
| `0x8104` | CTL_TASKS_RESP | 1 MiB | list of task_info, newest first, command cut to 80 bytes, no output (at most 256 per page) |
| `0x0105` | CTL_TASK | 4 | `u32 task_id` |
| `0x8105` | CTL_TASK_RESP | 70000 | task_info with output |

With `wait = 0`, CTL_EXEC is answered at once with the tasks in state QUEUED or SENT. With
`wait = 1`, the answer comes when every task has reached a final state.

### Master ↔ worker (`socketpair(AF_UNIX, SOCK_SEQPACKET)`)

One frame per message; the socket keeps message boundaries.

| Opcode | Name | Max body | Body |
|---|---|---|---|
| `0x0201` | ROUTE_EXEC | 4300 | `u32 host_id, u32 gen`, exec (master → worker) |
| `0x0202` | ROUTE_EXEC_RESULT | 65700 | `u32 host_id`, exec_result (worker → master) |
| `0x0203` | ROUTE_HOST_UP | 8 | `u32 host_id, u32 gen` (worker → master) |
| `0x0204` | ROUTE_HOST_DOWN | 8 | `u32 host_id, u32 gen` (worker → master) |
| `0x0205` | SHUTDOWN | 0 | — (master → worker) |

### Any link

| Opcode | Name | Max body | Body |
|---|---|---|---|
| `0xFFFF` | ERROR | 256 | `u16 code, str message` |

## Error codes

| Code | Name | Meaning |
|---|---|---|
| 1 | PROTOCOL | malformed frame or body, or a frame before HELLO |
| 2 | UNSUPPORTED | opcode not handled on this link |
| 3 | AUTH | wrong or unregistered agent key |
| 4 | FULL | host table or task queue full |
| 5 | NO_HOST | unknown host id, or no host online for `--all` |
| 6 | TIMEOUT | task passed its deadline |
| 7 | WORKER_DIED | the worker holding the host's connection crashed |
| 8 | DISCONNECTED | the host disconnected while its task was running |
| 9 | EXPIRED | task stayed queued for 300 s |
| 10 | BAD_REQUEST | invalid ctl request (empty command, bad timeout, unknown task id) |
| 11 | INTERNAL | server-side failure |

## Reserved ranges for extension modules

| Range | Module |
|---|---|
| `0x0300`–`0x03FF` | File transfer |
| `0x0400`–`0x04FF` | Reserved (auto-update, not planned) |
| `0x0500`–`0x05FF` | Security hardening (TLS transport requires no new opcode) |
| `0x0600`–`0x06FF` | Groups and alerts |

## Adding an opcode

1. Add `X(NAME, value, max_body)` to `MY_OPCODES`, inside your module's range. Responses set
   bit 15.
2. Add the body struct and `my_enc_*` / `my_dec_*` to `include/myrieye/msg.h` and
   `lib/msg.c`, using only `my_wr_*` / `my_rd_*`.
3. Add a round-trip test, including a truncated-body case, to `tests/test_msg.c`.
4. Register a handler in the receiving side's table (`server/agent_handlers.c`,
   `server/console.c` or `agent_rx[]` in `agent/agent.c`).
5. Document the body in this file, in the same PR.

## File upload (0x0300 range)

| Opcode | Name | Maximum body | Direction |
|---|---|---|---|
| `0x0300` | FILE_UPLOAD | 37000 | ctl → master; worker → agent |
| `0x8300` | FILE_UPLOAD_RESULT | 32 | agent → worker; master → ctl |
| `0x0301` | ROUTE_UPLOAD | 37008 | master → worker |
| `0x8301` | ROUTE_UPLOAD_RESULT | 40 | worker → master |
| `0x0302` | FILE_DOWNLOAD | 37000 | ctl → master; worker → agent; agent → worker |
| `0x0303` | ROUTE_DOWNLOAD | 37008 | master → worker |

FILE_UPLOAD body: `u32 host_id, u32 transfer_id, u8 action, u64 size,
u64 offset, u32 crc32, u16 mode, str path, bytes data`. All fields are present in every
request. Path is at most 4095 bytes, without embedded NUL; data is at most
32768 bytes. No trailing body bytes are accepted. Actions:

- 1 BEGIN: destination path, complete file size, IEEE CRC32, and the source's
  permission bits (`mode & 07777`); offset and data are empty/zero. Empty files
  have size and checksum zero.
- 2 CHUNK: sequential offset, chunk CRC32 and data; path and size are empty/zero.
- 3 FINISH: validate size and complete-file CRC32, then publish the temporary
  file by atomic rename, replacing the destination. Other action fields are zero.
- 4 CANCEL: remove the unfinished temporary file. Other action fields are zero.

FILE_UPLOAD_RESULT body: `u32 host_id, u32 transfer_id, u16 code`, where code is
zero for success or an existing protocol error code. Chunk and whole-file
checksum mismatches report BAD_REQUEST. Local filesystem failures report INTERNAL.
Master-side validation/routing failures use the existing ERROR response.

The master replaces the client-provided transfer_id with the ctl connection ID.
Each ctl connection owns one upload and must wait for each reply before sending
its next operation. Each agent session accepts one active upload; competing BEGIN
requests receive FULL without affecting it. Request IDs in ctl replies match the
original request. Internal request IDs are unique master-generated tokens, so late
replies cannot complete a newer operation. Internal CANCEL uses request ID zero.

ROUTE_UPLOAD prefixes the FILE_UPLOAD body with `u32 connection_generation`;
ROUTE_UPLOAD_RESULT prefixes the FILE_UPLOAD_RESULT body with the same field.
The master validates the worker, host, generation, transfer and request token on
replies. Workers deliver only to the matching host connection generation.

Uploads are cancelled on ctl disconnect, after 30 seconds without an acknowledged
operation, or at agent session end. The agent also expires idle uploads after 30
seconds, checked as frames arrive; connection receive timeouts cover a silent
server. Cancellation is best effort over IPC; agent expiry cleans up if cancellation
cannot be queued. No resume is supported. Temporary files are created securely,
then assigned the requested mode before publication; descriptors are
close-on-exec.
FINISH fsyncs the file before the rename and the
parent directory after it, so a finished upload survives a power loss.
The CLI command is `myrieye-ctl upload <host_id> [--mode NNNN] <local_path> <remote_path>`.
The CLI defaults to mode `0755`; `--mode` accepts one to four octal digits and
rejects non-octal values.
It scans the source for size and CRC32 before BEGIN, then sends chunks on the
same connection. The source must be a regular file; a changed size or checksum
during the second read aborts publication. Disconnect cancels incomplete uploads.

## Groups and alerts (0x0600 range)

| Opcode | Name | Maximum body | Direction |
|---|---|---|---|
| `0x0601` | CTL_TAG | 40 | ctl → master |
| `0x8601` | CTL_TAG_RESP | 0 | master → ctl |
| `0x0602` | CTL_TAGS | 8 | ctl → master |
| `0x8602` | CTL_TAGS_RESP | 1 MiB | master → ctl |
| `0x0603` | CTL_ALERTS | 8 | ctl → master |
| `0x8603` | CTL_ALERTS_RESP | 1 MiB | master → ctl |

A tag is 1 to 23 characters of `[A-Za-z0-9_.-]`. A host has at most 8 tags.
Tags belong to the host's machine id, so they survive reconnects and slot reuse.

CTL_TAG body: `u8 action, u32 host_id, str tag`. Action 1 adds the tag, 2 removes it.
No trailing bytes are accepted. Errors: NO_HOST for an unknown host, FULL when the host
already has 8 tags, BAD_REQUEST when removing a tag the host does not have.

CTL_TAGS body: the paged request `u32 offset, u32 filter_host_id` (filter is unused, send 0).
The reply is `u32 total, u32 n`, then n records `u32 host_id, u8 k, k × str tag`, one per
known host in host id order, at most 1024 per page.

CTL_ALERTS body: the paged request `u32 offset, u32 filter_host_id` (0 = all hosts). The
reply is `u32 total, u32 n`, then n records:

`u32 alert_id, u32 host_id, str hostname, u8 kind, u8 state, u16 value_pm,
u16 threshold_pm, u32 for_ms, u64 started_wall_ms, u64 changed_wall_ms`

at most 1024 per page. Active alerts come first (newest first), then the last 256 resolved
ones (newest first). Kinds: 0 offline, 1 cpu, 2 mem, 3 disk. States: 0 PENDING, 1 FIRING,
2 RESOLVED. `value_pm` is the last value seen; offline alerts carry 0 in both values.

FILE_DOWNLOAD uses the FILE_UPLOAD body and actions. A BEGIN names the remote
path; the agent replies with BEGIN containing size and whole-file CRC32, then
sequential CHUNK replies and FINISH. The client writes chunks to a temporary
file and atomically renames it after validating size and CRC32. ROUTE_DOWNLOAD
prefixes the body with `u32 connection_generation`.
