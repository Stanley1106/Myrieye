# Myrieye

## Project
- Myrieye is a multi-process endpoint management server with a custom binary protocol, written in C11 as a course final project.
- Three binaries: the server (master plus workers), the agent (runs on managed endpoints), and the CLI client. All link against `libmyrieye.so`.
- Architecture: `docs/ARCHITECTURE.md`. Wire protocol: `docs/PROTOCOL.md`.
- File uploads: `server/file_handlers.[ch]` routes requests; `agent/file.[ch]` receives
  chunks. `tests/upload_peer.c` is built by `make integration` for the upload protocol case.
- Groups and alerts (master only): `server/tags.[ch]` stores tags, `server/alerts.[ch]` is the
  alert engine, `server/group_handlers.[ch]` serves them; the CLI side is `console/groups.[ch]`.
- Load tests: `tools/bench.sh` drives the simulator and `tools/bench_plot.py` (standard library
  only) writes the charts and report into `bench-out/`, which is not committed.
- CLI upload logic is in `console/upload.[ch]`. Shared connection, request/reply,
  parsing and help helpers are in `console/cli.[ch]`; `console/main.c` dispatches commands.

## Commands
- Build: `make`
- All unit tests: `make test`
- One unit test: `make test T=test_proto`
- Unit tests with sanitizers: `make SAN=1 test`
- Security integration tests: `make security-test` (OpenSSL and Python 3 required)
- Integration tests: `make integration`
- One integration case: `tests/integration.sh <case>`
- Format: `make format`
- Check format: `make format-check`
- Load test report: `tools/bench.sh` (small run: `tools/bench.sh -l "50 200" -d 10 -r 2`)
- Install (bins, lib, systemd unit, env example): `sudo make install`, or `make install DESTDIR=/tmp/root` to stage
- Clean leftovers after a crash: `rm -f /dev/shm/myrieye-* /tmp/myrieye-*.sock`

## Always
- Prefix every library symbol with `my_` and put the public API under `include/myrieye/`.
- Return 0 on success and -1 with `errno` set on failure.
- Write and read wire fields with explicit big-endian put/get helpers. Never memcpy structs to the wire.
- Validate every length field before allocating or copying.
- A new opcode updates `MY_OPCODES`, `docs/PROTOCOL.md`, and adds a round-trip test in the same PR.
- Extension modules use their reserved opcode range: 0x0300 file transfer, 0x0400 reserved (auto-update, not planned), 0x0500 security, 0x0600 groups/alerts. Each adds one handler file and one table entry.
- Update this file in the same PR as any build, layout, or workflow change.
- When an agent repeats a mistake, add a rule here.

## Ask first
- Adding a dependency. Allowed today: libc, pthread, rt, and OpenSSL (libssl, libcrypto). Python 3 (standard library only) is allowed in `tools/` and `tests/`, never in the binaries.
- Changing the body layout of an existing opcode.
- Changing the shared-memory layout (this must bump `layout`).
- Touching another module's opcode range or handler files.
- Changing CI or the repository ruleset.

## Never
- Push or force-push to `main`.
- Commit `docs/superpowers/`, `*.env`, tokens, TLS private keys, host credential files, packet captures, or personal notes.
- Write custom cryptography. TLS and hashing come from OpenSSL.
- Use HTTP, WebSocket, or any existing application protocol.

## Gotchas
- clang-format is pinned to version 14 (the Ubuntu 22.04 package). Other versions format differently.
- Ctrl-C sends SIGINT to the whole process group: workers ignore it, the master shuts down.
- WSL usually has no systemd, so service checks are skipped there.
- Binaries find `libmyrieye.so` through RUNPATH `$ORIGIN/../lib`.

## Git
- Branch from `main` as `feat/...`, `fix/...`, `docs/...`, `ci/...`, or `build/...`.
- Commit subject is `type: summary` where type is one of `feat|fix|docs|test|refactor|build|ci|chore`. Use the imperative, at most 72 characters, one logical change per commit. Examples: `feat: add heartbeat handler`, `fix: close conn on bad crc`.
- Open a PR and merge with Rebase and merge only.
- No AI co-author or attribution trailers (`Co-Authored-By: Claude...`, "Generated with ...") in commits or PR bodies.

## Done means
- `make test`, `make SAN=1 test`, `make integration`, and `make format-check` all pass.
