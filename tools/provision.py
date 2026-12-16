#!/usr/bin/env python3
"""Offline lab PKI and independent per-machine credentials. Never deploy CA private key."""
import argparse
import ipaddress
import os
from pathlib import Path
import secrets
import subprocess


def openssl(*args):
    subprocess.run(['openssl', *map(str, args)], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def write_private(path, data):
    with path.open('x', encoding='utf-8') as f:
        f.write(data)
    path.chmod(0o600)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('directory', type=Path, help='new output directory (must not exist)')
    p.add_argument('--server-name', default='127.0.0.1', help='exact DNS name or IP')
    p.add_argument('--host', action='append', default=[], help='registered machine_id, repeatable')
    p.add_argument('--sim', type=int, default=0)
    p.add_argument('--sim-prefix', default='sim')
    a = p.parse_args()
    ids = a.host + [f'{a.sim_prefix}-{i:04d}' for i in range(a.sim)]
    if not 0 <= a.sim <= 4096 or not 1 <= len(ids) <= 4096 or len(set(ids)) != len(ids):
        p.error('1..4096 distinct machine IDs required')
    if any(not x or len(x.encode()) >= 64 or any(c in x for c in '\t\r\n\0') or x.startswith('#') for x in ids):
        p.error('invalid machine ID')
    try:
        ipaddress.ip_address(a.server_name)
        san = 'IP:' + a.server_name
    except ValueError:
        if not a.server_name or any(c not in 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-' for c in a.server_name):
            p.error('invalid DNS name')
        san = 'DNS:' + a.server_name
    os.umask(0o077)
    d = a.directory.resolve()
    d.mkdir(mode=0o700, parents=False, exist_ok=False)
    openssl('req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes', '-days', '3650', '-sha256', '-subj', '/CN=Myrieye Lab CA', '-addext', 'basicConstraints=critical,CA:TRUE,pathlen:0', '-addext', 'keyUsage=critical,keyCertSign,cRLSign', '-keyout', d/'ca.key', '-out', d/'ca.pem')
    openssl('req', '-new', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes', '-subj', '/CN=Myrieye Server', '-keyout', d/'server.key', '-out', d/'server.csr')
    write_private(d/'server.ext', f'basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName={san}\n')
    openssl('x509', '-req', '-in', d/'server.csr', '-CA', d/'ca.pem', '-CAkey', d/'ca.key', '-CAcreateserial', '-days', '365', '-sha256', '-extfile', d/'server.ext', '-out', d/'server.pem')
    (d/'server.csr').unlink(); (d/'server.ext').unlink()
    keys = {x: secrets.token_hex(24) for x in ids}
    write_private(d/'hosts.tsv', ''.join(f'{x}\t{k}\n' for x,k in keys.items()))
    (d/'agents').mkdir(mode=0o700)
    for x,k in keys.items():
        write_private(d/'agents'/(x.encode().hex()+'.tsv'), f'{x}\t{k}\n')
    if a.sim:
        write_private(d/'sim.tsv', ''.join(f'{x}\t{keys[x]}\n' for x in ids[len(a.host):]))
    print(f'Created {len(ids)} unique host credentials in {d}; keep ca.key offline.')


if __name__ == '__main__':
    main()
