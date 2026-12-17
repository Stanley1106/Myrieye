# Myrieye architecture

Myrieye is an endpoint management center: many agents connect to one server, the server
records each machine's status, and an operator runs commands on machines through a local
CLI. Wire formats are in [PROTOCOL.md](PROTOCOL.md).

## Processes

```
                       ┌────────────── myrieyed ───────────────┐
 myrieye-ctl ──UDS────▶│ master  (signalfd, console, router,    │
 (operator, local)     │          supervisor, audit log)        │
                       │   │ socketpair SEQPACKET ×N            │
                       │   ▼                                    │
 myrieye-agent ─TLS───▶│ worker 0..N-1 (epoll, agent conns)     │
 (real or --sim N)     │        ▲                               │
                       │        └── shm: host registry + stats ─┘
                       └────────────────────────────────────────┘
```

- **Master** (`server/master.c`): creates the IPC objects and the listen sockets, forks the
  workers (prefork), supervises and respawns them, serves the operator console
  (`server/console.c`), owns the task table (`server/tasks.c`) and routes tasks to workers
  (`server/router.c`). Every task state change goes to the audit log (`server/audit.c`).
- **Workers** (`server/worker.c`): each runs its own epoll loop. All workers share one TCP
  listen socket registered with `EPOLLEXCLUSIVE`, so a new connection wakes one worker, and
  connections waiting in the queue survive a worker crash. Agent frames are handled by the
  opcode table in `server/agent_handlers.c`.
- **Agent** (`agent/`): one process per managed machine, with a reader thread, a heartbeat
  thread, an exec thread and a signal thread. `--sim N` runs N simulated agents, one thread
  and one connection each, and prints latency and throughput.
- **ctl** (`console/`): one request per run over the master's Unix socket.
- **libmyrieye.so** (`lib/`, `include/myrieye/`): framing, CRC32, body codecs, buffers,
  socket helpers, logging, clocks. All three binaries link it.

## IPC

| Mechanism | Between | Carries |
|---|---|---|
| POSIX shared memory `/myrieye-<uid>` (`server/registry.c`) | master and every worker | host registry (4096 slots: identity, metrics, online, owning worker, generation) and atomic counters for `stats` |
| Robust process-shared mutex in that segment | master and every worker | guards the registry; a process that dies holding it is detected (`EOWNERDEAD`) and the lock is recovered |
| `socketpair(AF_UNIX, SOCK_SEQPACKET)`, one per worker (`server/ipc.c`) | master and one worker | ROUTE_EXEC, ROUTE_EXEC_RESULT, ROUTE_HOST_UP / DOWN, SHUTDOWN: one frame per message. The master never blocks on it: frames wait in a per-worker queue flushed on EPOLLOUT |
| Unix domain socket, mode 0600 | ctl and master | operator requests; only the owning user can connect |
| TLS 1.3 / TCP | agent and worker | HELLO, HEARTBEAT, EXEC, EXEC_RESULT |

`host_id` encodes its registry slot, so a heartbeat finds its host in O(1). Each HELLO bumps
the slot's **generation**. A worker's 1 s sweep closes any connection whose generation no
longer matches, so when a machine reconnects through another worker the stale connection is
dropped without any message between workers.

## Running a command

1. `myrieye-ctl exec 2 df -h` sends CTL_EXEC to the master.
2. The console creates one task per host (QUEUED) and asks the router to dispatch.
3. If the host is online and idle, the router looks up the owning worker and generation in
   the registry, sends ROUTE_EXEC, and marks the task SENT.
4. The worker finds the connection with that host and generation and sends EXEC. If the
   connection is gone, it replies ROUTE_HOST_DOWN so the master fails the task.
5. The agent's exec thread runs `/bin/sh -c` in a new process group, kills the whole group
   at the timeout, keeps at most 64 KiB of output, and sends EXEC_RESULT.
6. The worker forwards ROUTE_EXEC_RESULT; the master finishes the task, writes the audit
   line, answers a waiting ctl, and dispatches the host's next queued task.

### Task states

```
            dispatch                 EXEC_RESULT
  QUEUED ───────────────▶ SENT ─────────────────────▶ DONE
    │                       │
    │ 300 s in queue        ├── deadline (timeout + 2 s) ──▶ TIMEOUT
    ▼                       ├── host disconnected ─────────▶ FAILED (DISCONNECTED)
  EXPIRED                   └── worker crashed ────────────▶ FAILED (WORKER_DIED)
```

Each host runs one task at a time, in FIFO order, with at most 64 unfinished tasks per host.
Tasks for an offline host wait in the queue and are sent when it reconnects. The master
keeps the last 256 finished tasks for `tasks` / `task`; the audit log keeps everything as
TSV: time, task id, machine id, hostname, state, exit code, duration, command.

## Signals and shutdown

- The master blocks SIGINT, SIGTERM and SIGCHLD and reads them through a signalfd in its
  epoll loop; SIGPIPE is ignored.
- Workers read only SIGTERM through their own signalfd. SIGINT stays blocked, so Ctrl-C,
  which reaches the whole process group, is handled by the master alone. Workers also set
  `PR_SET_PDEATHSIG` so they exit if the master is killed.
- On SIGINT or SIGTERM the master disconnects ctl clients, sends SHUTDOWN to every worker,
  and reaps them for up to 5 s. A second signal, or the deadline, sends SIGKILL to the rest.
  Then it unlinks the shared memory and the socket file and exits 0.

## Reliability

| Mechanism | Where |
|---|---|
| Heartbeat; a host silent for 3 intervals goes offline | agent heartbeat thread, worker sweep |
| Agent reconnect with exponential backoff (1 s doubling to 30 s, ±20 % jitter) | `agent/backoff.c` |
| Handshake and request timeouts: HELLO within 5 s, EXEC deadline, I/O timeouts in agent and ctl | worker sweep, task table, `my_set_timeouts` |
| Graceful shutdown releasing every IPC object | master |
| Worker respawn with backoff (1 s doubling to 30 s; reset after 60 s alive); its hosts go offline and their running tasks fail | master |
| Robust mutex recovery after a crash inside the registry lock | `server/registry.c` |
| Stale shared memory or socket from a killed server is replaced; a live server is never replaced | master startup |
| Oversized or corrupt frames close the connection before the body is buffered | `my_frame_parse` |

## Course requirement mapping

| Course requirement | Where it lives |
|---|---|
| Client multi-threaded, ≥100 concurrent connections | `myrieye-agent --sim N`: one thread per simulated agent |
| Latency/throughput stats (bonus) | Simulator: connect and RTT histograms (p50/p95/p99/max), messages/s, per-second CSV; `tools/bench.sh` report ([BENCHMARK.md](BENCHMARK.md)) |
| Server multi-process (prefork / master-worker) | `myrieyed`: master + N preforked workers |
| IPC for state sync | Shared-memory registry + robust mutex + atomics; SEQPACKET master↔worker; Unix socket for ctl |
| Custom protocol with header + body | 20-byte header, [PROTOCOL.md](PROTOCOL.md) |
| Library shared by client and server | `libmyrieye.so` |
| Security (≥1) | TLS 1.3, per-host keys, verified server certificate, CRC32 framing; console socket mode 0600 |
| Reliability (≥1) | Heartbeat, reconnect, graceful shutdown, timeouts, worker respawn |
| GitHub + Makefile | top-level `Makefile`, CI in `.github/workflows/ci.yml` |

## Extension modules

Each module owns an opcode range and adds handler files; it does not edit another module's
files.

| Module | Scope | Opcodes | Depends on |
|---|---|---|---|
| File transfer | push / pull files, chunked, per-chunk and whole-file checksum | `0x0300` | — |
| Auto-update | server pushes a new agent binary; verify, replace, restart | `0x0400` | file transfer |
| Security hardening | TLS transport encryption, per-host keys, agent verifies server certificate | `0x0500` | — |
| Groups and alerts | host tags, exec by group, disk and offline alerts | `0x0600` | — |

Security is now integrated at the transport and HELLO authentication layers. The original
20-byte frame, opcodes, task state, shared-memory layout and IPC remain unchanged. Two
agents with the same valid machine ID and credential still take over the same slot, as in
the base design. A stolen host credential can impersonate that host; it must be revoked
and rotated. The operator console remains local and relies on OS permissions; there is no
new remote operator access or role-based authorization. The root agent must only be used
on authorized machines. See [SECURITY.md](SECURITY.md).

## Adding a handler

1. Define the opcode and body as described in [PROTOCOL.md](PROTOCOL.md#adding-an-opcode).
2. Write the handler with the signature
   `int fn(void *ctx, const struct my_hdr *h, const uint8_t *body)`:
   - agent frames in the worker: `ctx` is the `struct wconn *`; reply with `wconn_reply` or
     `wconn_error`;
   - ctl requests in the master: `ctx` is the `struct cclient *`; reply with `console_reply`
     or `console_error`;
   - server frames in the agent: `ctx` is the agent's state; add to `agent_rx[]`.
3. Put it in its own file (for example `server/file_handlers.c`) and add one line to the
   table. Return -1 only to close the connection.
4. Add a unit test for the body codec and an integration case in `tests/integration.sh`.

## File-upload flow

`server/file_handlers.c` routes FILE_UPLOAD operations from a ctl connection via
master/worker IPC to the authenticated agent. `agent/agent.c` adapts these messages
to the receiver in `agent/file.c`. BEGIN creates a temporary file beside the
destination; CHUNK validates sequential offsets and CRC32; FINISH validates the
complete file and atomically renames it. CANCEL and disconnect cleanup remove
unfinished files. Existing destination contents survive failed transfers.

The master tracks one pending operation per ctl client, with generation-checked
routing, unique internal request IDs, and a 30-second timeout. Each agent session
allows one active upload. These states are process-local; the shared-memory layout
is unchanged. `tests/upload_peer.c` drives the protocol for the `file_upload`
integration case. The `cli_upload` case exercises the user-facing command in
`console/upload.c`, which scans the local source before sending BEGIN, chunks
and FINISH over one ctl connection. `console/cli.c` provides shared request/reply,
argument parsing and help helpers; `console/main.c` dispatches the commands.
The source permission bits are carried in BEGIN and applied to the temporary file
before publication, so executable repair scripts remain executable after upload.

## Groups and alerts flow

Both live only in the master (`server/group_handlers.c`); workers and the shared-memory
layout are unchanged.

- **Tags** (`server/tags.c`) are keyed by machine id, so they survive reconnects, host-id
  changes and, through the tags file (`-g`, default `./myrieye-tags.tsv`), server restarts.
  Every change rewrites the file through a temporary file and `rename`; a failed write undoes
  the change and reports INTERNAL. The CLI resolves `--tag` to host ids with CTL_TAGS and then
  sends an ordinary CTL_EXEC, so exec, the task table and the audit log need no tag logic.
- **Alerts** (`server/alerts.c`) are evaluated by the master timer once per second against
  every known host in the registry, using the metrics from the last heartbeat. Each rule has a
  threshold and a `for` duration, following the Prometheus alert lifecycle:
  `PENDING` when the condition first holds, `FIRING` once it has held for the duration,
  `RESOLVED` when it clears. A pending alert that clears is dropped, which filters short
  spikes. While a host is offline its cpu/mem/disk alerts are frozen (the values are stale)
  and only the offline rule moves, so a host that dies does not also produce metric noise.
  FIRING and RESOLVED are logged as `alert FIRING ...` lines; `myrieye-ctl alerts` shows the
  active alerts and the last 256 resolved ones.

Rules are set with `myrieyed -A` (repeatable): `offline=SECONDS`, `cpu|mem|disk=PERCENT:SECONDS`
or `KIND=off`. Defaults: `offline=30 cpu=95:60 mem=90:60 disk=90:30`.

Known limits: alerts are not persisted (a restart forgets them and re-evaluates), there is no
notification channel besides the log and the CLI, and alerts are not grouped per tag.
