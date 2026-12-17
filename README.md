# Myrieye

Myrieye is an endpoint management center built as a course final project. A multi-process server manages many endpoint agents over a custom binary protocol over TLS 1.3 on TCP, written in C11 using OpenSSL for authenticated encryption.

- `myrieyed`: the server. A master process and preforked workers, sharing host state through POSIX shared memory.
- `myrieye-agent`: runs on each managed machine. It reports status and runs repair commands. `--sim N` simulates N machines for stress tests.
- `myrieye-ctl`: the operator CLI on the server machine.

How it works: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md). Wire format: [docs/PROTOCOL.md](docs/PROTOCOL.md). Security setup: [docs/SECURITY.md](docs/SECURITY.md).

## Build

Linux (original target Ubuntu 22.04; the secure version requires OpenSSL 1.1.1 or later and Python 3 for provisioning and security tests):

```bash
sudo apt install build-essential libssl-dev openssl python3
make
```

Binaries land in `build/bin/`, the shared library in `build/lib/libmyrieye.so`.

## Test

```bash
make test                # unit tests
make SAN=1 test          # unit tests with AddressSanitizer and UBSan
make integration         # starts real servers and agents
make security-test       # live TLS/authentication/tamper tests
make format-check        # needs clang-format 14
```

One case: `make test T=test_proto`, `tests/integration.sh exec_single`.

## Run a demo

Generate lab-only credentials once, from the project root. The default demo binds only to localhost. See [SECURITY.md](docs/SECURITY.md) for separate host deployment and key rotation.

```bash
python3 tools/provision.py pki --host demo-host --sim 100
MYRIEYE_CERT="$PWD/pki/server.pem" MYRIEYE_KEY="$PWD/pki/server.key" \
MYRIEYE_KEYS="$PWD/pki/hosts.tsv" build/bin/myrieyed -b 127.0.0.1
```

In a second terminal, simulate 100 machines for 30 seconds:

```bash
MYRIEYE_CA="$PWD/pki/ca.pem" MYRIEYE_KEYS="$PWD/pki/sim.tsv" \
  build/bin/myrieye-agent --sim 100 --duration 30
```

Example output format (historical example, not a TLS performance measurement):

```
simulating 100 agents against 127.0.0.1:9500
t=1s conns=100/100 hb/s=21.7 rtt p50=0.16ms p99=0.22ms errors=0
...
---- summary (30.1 s) ----
connections ok=100 failed=0
messages sent=603 received=603 execs=3 errors=0
throughput 40.0 msg/s
connect p50=3.58ms p95=57.34ms p99=57.34ms
rtt p50=0.16ms p95=0.19ms p99=0.26ms max=1.02ms
```

In a third terminal, run a real agent and use the CLI:

```bash
MYRIEYE_CA="$PWD/pki/ca.pem" \
MYRIEYE_KEYS="$PWD/pki/agents/64656d6f2d686f7374.tsv" \
  build/bin/myrieye-agent --machine-id demo-host
build/bin/myrieye-ctl hosts
build/bin/myrieye-ctl stats
build/bin/myrieye-ctl exec 101 uptime -p
build/bin/myrieye-ctl exec 1,2,3 hostname
build/bin/myrieye-ctl exec --all --async df -h /
build/bin/myrieye-ctl tasks
build/bin/myrieye-ctl task 1
build/bin/myrieye-ctl upload 101 ./report.bin /tmp/report.bin
build/bin/myrieye-ctl tag 101 lab
build/bin/myrieye-ctl exec --tag lab uptime -p
build/bin/myrieye-ctl alerts
```

```
$ myrieye-ctl hosts
ID    HOSTNAME             OS               IP                 CPU    MEM   DISK STATUS   LASTSEEN QUEUED
1     sim-0000             Simulated        127.0.0.1        43.9%  56.4%  54.3% online         4s      0
2     sim-0002             Simulated        127.0.0.1        96.1%  35.6%   6.6% online         2s      0
...
$ myrieye-ctl exec 1,2,3 hostname
TASK   HOST   HOSTNAME             STATE     EXIT  DURATION COMMAND
1      1      sim-0000             DONE         0       0ms hostname
2      2      sim-0002             DONE         0       0ms hostname
3      3      sim-0003             DONE         0       0ms hostname
$ myrieye-ctl exec 63 uptime -p
simulated: uptime -p
[sim-0063] task=1 exit=0 (0 ms)
```

Simulated hosts answer every command with `simulated: <command>`; real agents run it with `/bin/sh -c`. `exec` waits for results unless `--async` is given. A command for an offline host waits in the queue until the host reconnects, for up to 5 minutes. Ctl exit codes: 0 ok, 1 usage, 2 server error, 3 cannot connect, 4 task failed or nonzero exit. Every task state change is appended to `./myrieye-audit.log`.

`upload <host_id> <local_path> <remote_path>` sends a regular local file to an online
real agent. Paths with spaces must be quoted. It validates per-chunk and whole-file
CRC32 before atomically replacing the destination; failed transfers preserve the
existing destination. The remote path must be absolute and its directory must
already exist. Uploaded files preserve the source permission bits. Upload exit
codes are 0 for success, 1 for invalid arguments, 2 for
a server/agent error, 3 for a connection failure, and 4 for a local file failure.

Groups and alerts: `tag`/`untag <host_id> <tag>` put hosts in groups, `tags [tag]` lists them,
and `hosts --tag T` or `exec --tag T ...` act on a group. Tags are saved in
`./myrieye-tags.tsv` (`myrieyed -g`). `alerts [host_id]` lists offline, cpu, mem and disk
alerts as PENDING, FIRING or RESOLVED; set the rules with `myrieyed -A`, for example
`-A disk=80:30 -A offline=10 -A cpu=off`. See
[ARCHITECTURE.md](docs/ARCHITECTURE.md#groups-and-alerts-flow).

Load test report: `tools/bench.sh` runs 100, 500 and 1000 simulated agents and writes CSV
files, SVG charts and `report.md` to `bench-out/`. See [BENCHMARK.md](docs/BENCHMARK.md).

Press Ctrl-C on the server to shut down. It stops the workers and removes its shared memory and socket file.

Server options: `myrieyed -h`. Agent options: `myrieye-agent -h`.

## Install the agent as a service

```bash
sudo make install                        # /usr/local/bin, /usr/local/lib, systemd unit
sudo cp /etc/myrieye/agent.env.example /etc/myrieye/agent.env
sudo chmod 600 /etc/myrieye/agent.env    # set server address, CA and this host's key file
# Install only ca.pem and this endpoint's own key file, owned by root, mode 0600.
# Register the /etc/machine-id value on the server before starting the service.
sudo systemctl daemon-reload
sudo systemctl enable --now myrieye-agent
```

The agent runs as root so repair commands can manage services and packages. Read the known limits in [ARCHITECTURE.md](docs/ARCHITECTURE.md#extension-modules) before deploying it outside a lab. Remove it with `sudo make uninstall`.

## Contributing

Rules for humans and AI tools are in [AGENTS.md](AGENTS.md): branch from `main`, use `type: summary` commits, open a pull request, and merge with Rebase and merge only. CI must pass (`build-test`, `sanitizers`, `format`).

### Contributing with AI tools

`CLAUDE.md` contains only `@AGENTS.md`, so Claude Code loads the same rules. The first time you open the project, Claude Code asks once to approve that import; approve it. Codex, Cursor and GitHub Copilot read `AGENTS.md` directly.
