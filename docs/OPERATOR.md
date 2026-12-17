# Operator guide

How to run a lab fleet and drive it from `myrieye-ctl`. Credentials and separate-host
deployment: [SECURITY.md](SECURITY.md).

## Start a lab fleet

Generate lab-only credentials once, from the project root. The default demo binds only to
localhost.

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

In a third terminal, run a real agent:

```bash
MYRIEYE_CA="$PWD/pki/ca.pem" \
MYRIEYE_KEYS="$PWD/pki/agents/64656d6f2d686f7374.tsv" \
  build/bin/myrieye-agent --machine-id demo-host
```

## Console commands

```bash
build/bin/myrieye-ctl hosts
build/bin/myrieye-ctl stats
build/bin/myrieye-ctl exec 101 uptime -p
build/bin/myrieye-ctl exec 1,2,3 hostname
build/bin/myrieye-ctl exec --all --async df -h /
build/bin/myrieye-ctl tasks
build/bin/myrieye-ctl task 1
build/bin/myrieye-ctl upload 101 ./fix.sh /tmp/fix.sh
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
```

**Tasking.** Simulated hosts answer every command with `simulated: <command>`; real agents
run it with `/bin/sh -c`. `exec` waits for results unless `--async` is given. A command for an
offline host waits in the queue until the host reconnects, for up to 5 minutes. Every task
state change is appended to `./myrieye-audit.log`.

**Upload.** `upload <host_id> [--mode NNNN] <local_path> <remote_path>` sends a regular local
file to an online real agent. The file lands with mode `0755`, so it can be run with `exec`
right away; `--mode` sets another octal mode. Each chunk and the whole file are checked with
CRC32 before the destination is replaced atomically; a failed transfer leaves the old file in
place. The remote path must be absolute and its directory must already exist.

**Groups and alerts.** `tag`/`untag <host_id> <tag>` put hosts in groups, `tags [tag]` lists
them, and `hosts --tag T` or `exec --tag T ...` act on a group. Tags are saved in
`./myrieye-tags.tsv` (`myrieyed -g`). `alerts [host_id]` lists offline, cpu, mem and disk alerts
as PENDING, FIRING or RESOLVED; set the rules with `myrieyed -A`, for example
`-A disk=80:30 -A offline=10 -A cpu=off` (offline is in seconds). See
[ARCHITECTURE.md](ARCHITECTURE.md#groups-and-alerts-flow).

**Exit codes.** 0 ok, 1 usage, 2 server error, 3 cannot connect, 4 task or upload failed
(for `upload`, 4 also covers a local file error).

**Shutdown.** Press Ctrl-C on the server. It stops the workers and removes its shared memory
and socket file; agents keep retrying and reconnect when it comes back.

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

The agent runs as root so repair commands can manage services and packages. Read the known
limits in [ARCHITECTURE.md](ARCHITECTURE.md#extension-modules) before deploying it outside a
lab. Remove it with `sudo make uninstall`.
