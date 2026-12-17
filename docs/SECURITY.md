# Security Protocol and Deployment

## 1. Security Architecture

Myrieye uses OpenSSL TLS 1.3 to protect TCP connections between agents and the server. The original 20-byte frame header, body, opcodes, CRC32, IPC mechanisms, shared-memory layout, task handling, and heartbeat mechanisms are preserved.

The connection sequence is:

1. The agent establishes a TCP connection.
2. A TLS 1.3 handshake is performed.
3. The agent verifies the server certificate chain, validity period, and DNS name or IP address.
4. The agent sends a HELLO frame containing its machine ID and unique key through the encrypted connection.
5. The server checks the registered host key using a constant-time comparison.
6. After successful authentication, the server returns HELLO_ACK.
7. Normal heartbeat, task execution, and result reporting begin.

TLS authenticated encryption protects the confidentiality and integrity of complete application frames in both directions.

CRC32 remains a framing and transmission error check, not a cryptographic authentication mechanism.

TLS 1.2, plaintext TCP, and fallback to plaintext are not supported. TLS session caching, session tickets, and early data are disabled.

Server authentication uses certificates. Agent authentication uses independent per-host keys inside the TLS connection. This is not mutual TLS (mTLS).

The master loads the TLS context and host key registry before forking workers. Workers handle nonblocking TLS connections using epoll. Agent SSL operations are serialized using a mutex.

## 2. Build Requirements

The target environment is Ubuntu 22.04 or another compatible Linux distribution.

Required dependencies:

- C11 compiler and GNU Make
- OpenSSL 1.1.1 or later
- OpenSSL development headers
- OpenSSL command-line tools
- Python 3
- clang-format 14 for formatting checks

Install the required packages:

```bash
sudo apt update
sudo apt install build-essential libssl-dev openssl python3
```

Build and test:

```bash
make
make test
make SAN=1 test
make integration
make security-test
make format-check
```

Integration tests generate temporary certificates and credentials.

## 3. Credential Provisioning

Identify each agent using its machine ID:

```bash
cat /etc/machine-id
```

A custom machine ID may be specified using `--machine-id` for testing.

Generate a private CA, server certificate, and independent host credentials:

```bash
python3 tools/provision.py pki \
  --server-name 127.0.0.1 \
  --host host-a --host host-b --sim 100
```

The output directory must not already exist.

For remote deployment, replace the server name with the actual IP address or DNS name used by agents. It must match the certificate Subject Alternative Name (SAN).

| File | Purpose |
|---|---|
| ca.key | Private CA signing key; keep offline |
| ca.pem | Trusted CA certificate for agents |
| server.pem | Server TLS certificate |
| server.key | Server TLS private key |
| hosts.tsv | Authorized host credential registry |
| agents/*.tsv | Individual agent credentials |
| sim.tsv | Credentials for simulated agents |

Each host receives an independent 192-bit random key, represented by 48 lowercase hexadecimal characters.

The registry format is one machine ID and key per line, separated by a tab. Blank lines and lines starting with `#` are ignored. Up to 4096 entries are supported.

Duplicate machine IDs and duplicate keys are rejected. Credential files must be regular files owned by the executing user, with no group or other access. Symbolic links are rejected.

Use mode 0600 for private credential files.

## 4. Local Deployment

### Server

```bash
export MYRIEYE_CERT="$PWD/pki/server.pem"
export MYRIEYE_KEY="$PWD/pki/server.key"
export MYRIEYE_KEYS="$PWD/pki/hosts.tsv"

build/bin/myrieyed -b 127.0.0.1 -p 9500 -w 4
```

### Agent

```bash
export MYRIEYE_CA="$PWD/pki/ca.pem"
export MYRIEYE_KEYS="$PWD/pki/agents/686f73742d61.tsv"

build/bin/myrieye-agent -H 127.0.0.1 -p 9500 \
  --machine-id host-a
```

The filename above is the hexadecimal UTF-8 representation of `host-a`.

### Operator Console

```bash
build/bin/myrieye-ctl hosts
build/bin/myrieye-ctl stats
build/bin/myrieye-ctl tasks
```

### Simulated Agents

```bash
MYRIEYE_CA="$PWD/pki/ca.pem" \
MYRIEYE_KEYS="$PWD/pki/sim.tsv" \
  build/bin/myrieye-agent --sim 100 --duration 30
```

The default simulated machine IDs begin with `sim-0000`. Custom simulation prefixes must match the provisioning configuration.

## 5. Remote Deployment

Distribute credentials through a trusted and secure management channel.

Each agent should receive only its own credential file and the trusted CA certificate.

Never distribute the CA private key, server private key, or complete host registry to an agent.

For service deployment, place the CA certificate and individual host credential file under `/etc/myrieye/` and configure `agent.env`.

The server address must match the certificate SAN.

Legacy plaintext agents and shared-token authentication are no longer supported. The old `-t` option is rejected, and `MYRIEYE_TOKEN` is no longer used.

## 6. Key Management

### Registration

Generate an independent random key for each new host. Add its machine ID and key to the server registry, and securely install its individual credential file.

### Rotation

Replace the affected host key in both the server registry and the corresponding agent credential file.

Restart the server and affected agents to reload credentials. Old credentials must not be accepted as a fallback.

### Revocation

Remove the compromised host entry from the registry and restart the server to invalidate existing sessions. An empty registry is not supported; stop the server when revoking the last registered host.

### Certificate Renewal

Use the trusted offline CA to issue a new server certificate with the correct SAN and serverAuth usage.

Replace the server certificate and private key, then restart the server.

If the CA private key is compromised, replace the trust root and securely distribute the new CA certificate to every agent.

## 7. Security Testing

Run the automated security integration tests:

```bash
make security-test
```

The tests cover:

- Bidirectional encrypted communication
- TLS record tampering
- Plaintext and protocol downgrade rejection
- Incorrect host credentials
- Host identity impersonation
- Unregistered hosts
- Untrusted server certificates
- Expired certificates

### Packet Capture Verification

Packet capture requires tcpdump or Wireshark and appropriate permissions.

Before starting the local agent, capture traffic using:

```bash
sudo tcpdump -i lo -s 0 -U \
  -w myrieye-tls.pcap 'tcp port 9500'
```

Start the agent and allow heartbeat messages to be exchanged.

Open the capture in Wireshark and decode TCP port 9500 as TLS if necessary.

Verify that TLS 1.3 is negotiated and encrypted records are exchanged in both directions.

The automated TCP stream tests do not replace network-interface packet capture.

### Decrypting a Capture for a Demo

To show the custom frames inside the TLS records, start the server (or an agent)
with `MYRIEYE_KEYLOG` set. It appends the TLS session secrets to that file in the
NSS key log format, created with mode 0600, and logs a warning at startup.

```bash
MYRIEYE_KEYLOG=/tmp/myrieye-keylog build/bin/myrieyed -b 127.0.0.1 -p 9500 -w 4
```

In Wireshark, set Preferences → Protocols → TLS → (Pre)-Master-Secret log filename
to that file. The capture then shows the decrypted Myrieye frames.

The key log decrypts every session it covers. Use it only for local demos, never on
real hosts, and delete the file afterwards. It is off unless the variable is set.

Do not commit packet captures, private keys, credential registries, or session secrets to the repository.

## 8. Known Limitations

- Credential updates require service restarts.
- Automatic key rotation is not implemented.
- Online CRL and OCSP checking are not implemented.
- Hardware security modules are not supported.
- Per-connection rate limiting is not implemented.
- Role-based operator authorization is not implemented.
- A stolen host key can impersonate that registered host until revoked.
- The local operator console relies on operating-system permissions.

Myrieye is a course project and has not undergone a production security audit.

Only deploy agents on authorized machines.
