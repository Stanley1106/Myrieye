<p align="center"><img src="docs/media/myrieye-logo.png" alt="Myrieye logo" width="200"></p>

# Myrieye

**A command-and-control (C2) framework, built from scratch in C.**

Myrieye has the three parts every C2 framework has: an implant (`myrieye-agent`) that calls
home over TLS 1.3, authenticated in both directions, a multi-process teamserver (`myrieyed`) that tracks
every implant in shared memory, and an operator console (`myrieye-ctl`) that tasks one host,
a group, or every host at once. Everything on the wire is our own binary protocol. It is a
network systems course final project.

![1,016 implants checking in and taking one command](docs/media/myrieye-graph.gif)

<sub>Drawn from a real run's teamserver log: every node, task and result is a real event.</sub>

## What is C2

Command and control is the server side of malware. After a machine is compromised, the implant
on it calls home to the attacker's server, waits for tasks, runs them and sends the results
back, so one operator can drive hundreds of hosts. Frameworks such as Cobalt Strike, Sliver,
Mythic and Havoc are built around this loop.

We analyze malware, and a sample only ever shows the implant side. We wanted to know how the
other side is built: how a server keeps thousands of implants connected, queues tasks for hosts
that are offline, and makes sure only its own implants get in. So we built one.

| C2 building block | In Myrieye |
|---|---|
| Teamserver | `myrieyed`: master + preforked workers, state in POSIX shared memory |
| Implant | `myrieye-agent`: check-in with HELLO, heartbeat beacon (5 s by default), auto-reconnect |
| Listener | TLS 1.3 on TCP `:9500`, custom 20-byte frame header with CRC32 |
| Operator client | `myrieye-ctl`, over a local Unix socket (mode 0600) |
| Tasking | task queue per host; tasks wait for offline hosts for up to 5 minutes |
| Payload drop | `upload`: chunked, checksummed, atomic, executable on arrival |
| Target groups | `tag`, `exec --tag` |
| Implant authentication | per-host keys; the implant pins the teamserver's CA |
| Operation log | every task state change goes to an append-only audit log |

## Architecture

```mermaid
flowchart LR
    ctl["myrieye-ctl<br/>operator"] -- "Unix socket" --> M
    subgraph S["myrieyed (teamserver)"]
        M["master<br/>tasks · alerts · audit"]
        W1["worker 1<br/>epoll"]
        W2["worker N<br/>epoll"]
        SHM[("shared memory<br/>host registry")]
        M -- "SEQPACKET" --- W1
        M -- "SEQPACKET" --- W2
        M --- SHM
        W1 --- SHM
        W2 --- SHM
    end
    W1 -- "TLS 1.3 + custom frames" --- A1["agent"]
    W1 --- A2["agent"]
    W2 --- A3["agent ×N<br/>or --sim N"]
```

- The master owns tasks, alerts and the audit log. Preforked workers own the agent
  connections, each running its own epoll loop. Workers that crash are respawned.
- The host registry lives in shared memory behind a robust mutex, so every process sees the
  same fleet.
- `libmyrieye.so` holds the framing, protocol, TLS, logging and socket code that the server,
  the agent and the console all share.

Details: [ARCHITECTURE.md](docs/ARCHITECTURE.md) · wire format:
[PROTOCOL.md](docs/PROTOCOL.md) · trust model: [SECURITY.md](docs/SECURITY.md).

## In action

Real runs on one laptop: 3 real agents plus simulated ones.

![Fleet tasking](docs/media/01-fleet-tasking.gif)

| | |
|---|---|
| ![Graceful shutdown and reconnect](docs/media/02-graceful-shutdown.gif) | ![Encrypted, authenticated channel](docs/media/03-secure-channel.gif) |
| **Shutdown and reconnect.** Ctrl-C frees the shared memory; agents come back on their own. | **Secure channel.** TLS 1.3 with a verified certificate; a forged key is refused at HELLO. |
| ![Push a script, run it](docs/media/04-file-push.gif) | ![Groups and alerts](docs/media/05-groups-alerts.gif) |
| **Payload drop.** Upload a script and execute it as root on the host. | **Groups and alerts.** Task a group; a dead host raises an offline alert. |

![1000 agents](docs/media/06-load-1000.gif)

The MP4 versions are in [docs/media](docs/media).

## Load

One WSL2 laptop, server and simulated agents on the same machine, 4 workers, 1 s heartbeat:

| agents | connected | heartbeat p99 | run a command on all of them | server memory | errors |
|---:|---:|---:|---:|---:|---:|
| 100 | 100 | 0.38 ms | 19 ms | 43 MB | 0 |
| 1000 | 1000 | 0.77 ms | 76 ms | 79 MB | 0 |
| 4096 (design cap) | 4096 | 164 ms | 582 ms | 216 MB | 0 |

Method, charts and where it breaks past the cap: [BENCHMARK.md](docs/BENCHMARK.md).

## Quick start

Linux (target Ubuntu 22.04; OpenSSL 1.1.1 or later):

```bash
sudo apt install build-essential libssl-dev openssl python3
make
```

Binaries land in `build/bin/`, the shared library in `build/lib/libmyrieye.so`. To start a lab
fleet with lab-only credentials and drive it from the console, follow
[OPERATOR.md](docs/OPERATOR.md).

```bash
make test                # unit tests
make SAN=1 test          # unit tests with AddressSanitizer and UBSan
make integration         # starts real servers and agents
make security-test       # live TLS, authentication and tamper tests
make format-check        # needs clang-format 14
tools/bench.sh           # load test: 100, 500, 1000 agents
```

## Course requirements

| Requirement | Where |
|---|---|
| Multi-threaded client, ≥100 concurrent connections | `myrieye-agent --sim N`, one thread and one TLS connection per agent |
| Latency and throughput (bonus) | simulator histograms, per-second CSV, `tools/bench.sh` report |
| Multi-process server | master + preforked workers |
| IPC | shared memory + robust mutex, SEQPACKET socketpairs, Unix socket for the console |
| Custom protocol | 20-byte header (magic, version, flags, opcode, request ID, length, CRC32) + body |
| Shared library | `libmyrieye.so`, linked by server, agent and console |
| Security | TLS 1.3, per-host keys, verified server certificate, CRC32 framing |
| Reliability | heartbeat + reconnect, graceful shutdown, request timeouts, worker respawn |
| Build | top-level `Makefile`, CI on every pull request |

## Team

| Member | GitHub | Module |
|---|---|---|
| 陳威翰 | [Stanley1106](https://github.com/Stanley1106) | Core and integration: shared library, protocol, master/worker, shared memory, task model, agent, console, CI, reviews |
| 曹莛宥 | [TPingGai](https://github.com/TPingGai) | Security (`0x0500`): TLS 1.3 transport, per-host keys, server certificate verification |
| 黃信誌 | [MercuryNearTheMoon](https://github.com/MercuryNearTheMoon) | File transfer (`0x0300`): chunked upload with checksums, file download |
| 賴要宏 | [mimimaomao1117](https://github.com/mimimaomao1117) | Groups and alerts (`0x0600`), load test and report |

## Use responsibly

The agent runs as root and executes whatever the operator sends. Install it only on machines
you own or are authorized to manage.

## Contributing

Rules for humans and AI tools are in [AGENTS.md](AGENTS.md): branch from `main`, use
`type: summary` commits, open a pull request, and merge with Rebase and merge only. CI must
pass (`build-test`, `sanitizers`, `format`). `CLAUDE.md` contains only `@AGENTS.md`, so Claude
Code loads the same rules; Codex, Cursor and GitHub Copilot read `AGENTS.md` directly.
