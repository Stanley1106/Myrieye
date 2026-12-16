#!/usr/bin/env python3
"""Live TLS integration tests, using only localhost and temporary credentials."""
import os
from pathlib import Path
import select
import signal
import socket
import ssl
import subprocess
import tempfile
import threading
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / os.getenv('BUILD', 'build')
BIN = BUILD / 'bin'


def eventually(fn, seconds=6):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if fn():
            return True
        time.sleep(.05)
    return False


def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


class Relay:
    """Capture real TCP byte streams without privileged packet capture; optionally corrupt one record."""
    def __init__(self, destination):
        self.listener = socket.socket()
        self.listener.bind(('127.0.0.1', 0))
        self.listener.listen()
        self.listener.settimeout(.1)
        self.port = self.listener.getsockname()[1]
        self.destination = destination
        self.streams = [bytearray(), bytearray()]
        self.arm = None
        self.flipped = threading.Event()
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def run(self):
        try:
            while not self.stop.is_set():
                try:
                    client, _ = self.listener.accept()
                    break
                except TimeoutError:
                    continue
            else:
                return
            with client, socket.create_connection(('127.0.0.1', self.destination), timeout=3) as server:
                client.settimeout(3)
                sockets = [client, server]
                buffers = [bytearray(), bytearray()]
                while not self.stop.is_set():
                    ready, _, _ = select.select(sockets, [], [], .1)
                    for sock in ready:
                        direction = sockets.index(sock)
                        chunk = sock.recv(65536)
                        if not chunk:
                            return
                        buffers[direction].extend(chunk)
                        buf = buffers[direction]
                        while len(buf) >= 5:
                            n = 5 + int.from_bytes(buf[3:5], 'big')
                            if len(buf) < n:
                                break
                            record = bytearray(buf[:n]); del buf[:n]
                            self.streams[direction].extend(record)
                            if self.arm == direction and record[0] == 23:
                                record[-1] ^= 1
                                self.arm = None
                                self.flipped.set()
                            sockets[1-direction].sendall(record)
        except (OSError, ValueError):
            return

    def close(self):
        self.stop.set()
        self.listener.close()
        self.thread.join(4)


class Security(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix='myrieye-sec-')
        cls.root = Path(cls.tmp.name)
        cls.pki = cls.root / 'pki'
        cls.fake = cls.root / 'fake'
        for d in (cls.pki, cls.fake):
            subprocess.run(['python3', str(ROOT/'tools/provision.py'), str(d), '--host', 'host-a', '--host', 'host-b'], check=True, stdout=subprocess.DEVNULL)
        cls.keys = dict(line.split('\t') for line in (cls.pki/'hosts.tsv').read_text().splitlines())
        ext = cls.root/'extensions'
        ext.write_text('basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName=IP:127.0.0.1\n')
        csr = cls.root/'expired.csr'
        subprocess.run(['openssl','req','-new','-key',str(cls.pki/'server.key'),'-subj','/CN=Expired','-out',str(csr)],check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.run(['openssl','x509','-req','-in',str(csr),'-CA',str(cls.pki/'ca.pem'),'-CAkey',str(cls.pki/'ca.key'),'-CAcreateserial','-days','0','-extfile',str(ext),'-out',str(cls.root/'expired.pem')],check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1.1)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.procs = []
        self.relays = []
        self.logs = []
        self.dir = Path(tempfile.mkdtemp(dir=self.root))
        self.sock = self.dir/'ctl.sock'
        self.port = free_port()
        self.env = os.environ.copy()
        self.env.update(MYRIEYE_KEYS=str(self.pki/'hosts.tsv'), MYRIEYE_CA=str(self.pki/'ca.pem'), MYRIEYE_CERT=str(self.pki/'server.pem'), MYRIEYE_KEY=str(self.pki/'server.key'))

    def tearDown(self):
        for proc in reversed(self.procs):
            if proc.poll() is None:
                os.killpg(proc.pid, signal.SIGTERM)
                try: proc.wait(4)
                except subprocess.TimeoutExpired:
                    os.killpg(proc.pid, signal.SIGKILL); proc.wait()
        for relay in self.relays:
            relay.close()
        for log in self.logs:
            log.close()

    def spawn(self, args, env):
        log = open(self.dir/f'proc-{len(self.procs)}.log','w+')
        self.logs.append(log)
        p = subprocess.Popen(args, env=env, stdout=log, stderr=log, start_new_session=True)
        self.procs.append(p)
        return p

    def start(self, cert=None, key=None):
        env = self.env.copy()
        if cert: env['MYRIEYE_CERT'] = str(cert)
        if key: env['MYRIEYE_KEY'] = str(key)
        self.spawn([BIN/'myrieyed','-b','127.0.0.1','-p',str(self.port),'-w','2','-i','2000','-s',str(self.sock),'-n',f'/myrieye-sec-{os.getpid()}-{self.port}','-a',str(self.dir/'audit')],env)
        self.assertTrue(eventually(lambda: self.ctl('stats').returncode == 0))

    def ctl(self, *args):
        return subprocess.run([BIN/'myrieye-ctl','-s',str(self.sock),*args],capture_output=True,text=True,timeout=5)

    def online(self):
        out = self.ctl('stats').stdout
        return next((int(l.split()[1]) for l in out.splitlines() if l.startswith('hosts_online')), -1)

    def client(self, port=None, name='127.0.0.1'):
        ctx = ssl.create_default_context(cafile=str(self.pki/'ca.pem'))
        ctx.minimum_version = ctx.maximum_version = ssl.TLSVersion.TLSv1_3
        s = socket.create_connection(('127.0.0.1', port or self.port),timeout=3)
        try: return ctx.wrap_socket(s,server_hostname=name)
        except BaseException: s.close(); raise

    def frame(self, mid, key):
        return subprocess.check_output([BUILD/'tests/mkframe','hello','1',key,mid])

    @staticmethod
    def reply(s):
        b = b''
        while len(b) < 20:
            x = s.recv(20-len(b))
            if not x: return None
            b += x
        return int.from_bytes(b[4:6], 'big')

    def agent(self, port=None, host='127.0.0.1'):
        env = self.env.copy()
        env['MYRIEYE_KEYS'] = str(self.pki/'agents'/('host-a'.encode().hex()+'.tsv'))
        return self.spawn([BIN/'myrieye-agent','-H',host,'-p',str(port or self.port),'--machine-id','host-a'],env)

    def test_legal_wrong_unknown_and_impersonation(self):
        self.start()
        for mid,key in [('host-a','0'*48),('host-b',self.keys['host-a']),('unknown',self.keys['host-a'])]:
            with self.client() as s:
                s.sendall(self.frame(mid,key))
                self.assertEqual(self.reply(s),0xffff)
        self.assertEqual(self.online(),0)
        self.agent()
        self.assertTrue(eventually(lambda:self.online()==1))

    def test_plaintext_and_tls12_rejected(self):
        self.start()
        with socket.create_connection(('127.0.0.1',self.port),timeout=3) as s:
            s.sendall(self.frame('host-a',self.keys['host-a']))
            try: self.assertEqual(s.recv(4096),b'')
            except ConnectionResetError: pass
        ctx=ssl.create_default_context(cafile=str(self.pki/'ca.pem'))
        ctx.maximum_version=ssl.TLSVersion.TLSv1_2
        with socket.create_connection(('127.0.0.1',self.port),timeout=3) as s:
            with self.assertRaises(ssl.SSLError): ctx.wrap_socket(s,server_hostname='127.0.0.1')
        self.assertEqual(self.online(),0)

    def test_fake_server(self):
        self.start(self.fake/'server.pem',self.fake/'server.key')
        self.agent()
        self.assertTrue(eventually(lambda: 'connect to' in (self.dir/'proc-1.log').read_text()))
        self.assertEqual(self.online(),0)
        with self.assertRaises(ssl.SSLCertVerificationError): self.client()

    def test_expired_server(self):
        self.start(self.root/'expired.pem')
        self.agent()
        self.assertTrue(eventually(lambda: 'connect to' in (self.dir/'proc-1.log').read_text()))
        self.assertEqual(self.online(),0)
        with self.assertRaises(ssl.SSLCertVerificationError): self.client()

    def test_wrong_server_name(self):
        self.start()
        self.agent(host='localhost')
        self.assertTrue(eventually(lambda: 'connect to' in (self.dir/'proc-1.log').read_text()))
        self.assertEqual(self.online(),0)
        with self.assertRaises(ssl.SSLCertVerificationError): self.client(name='localhost')

    def test_capture_encrypted_both_directions(self):
        self.start()
        relay=Relay(self.port); self.relays.append(relay)
        self.agent(relay.port)
        self.assertTrue(eventually(lambda:self.online()==1))
        result=self.ctl('exec','1','echo','MYRIEYE_SECURITY_MARKER_831')
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertIn('MYRIEYE_SECURITY_MARKER_831',result.stdout)
        for direction, stream in enumerate(relay.streams):
            self.assertGreater(len(stream),100)
            self.assertNotIn(b'MYRIEYE_SECURITY_MARKER_831',stream)
            self.assertNotIn(self.keys['host-a'].encode(),stream)
            self.assertIn(23,[stream[i] for i in record_offsets(stream)])
            print(f'  TCP stream direction={direction}: {len(stream)} bytes; no plaintext marker or host key',flush=True)

    def test_tampered_agent_record(self):
        self.start()
        relay=Relay(self.port); self.relays.append(relay)
        with self.client(relay.port) as s:
            relay.arm=0
            s.sendall(self.frame('host-a',self.keys['host-a']))
            self.assertTrue(relay.flipped.wait(3))
            try: self.assertIsNone(self.reply(s))
            except (ssl.SSLError, ConnectionResetError): pass
        self.assertEqual(self.online(),0)

    def test_tampered_server_record(self):
        self.start()
        relay=Relay(self.port); self.relays.append(relay)
        with self.client(relay.port) as s:
            relay.arm=1
            s.sendall(self.frame('host-a',self.keys['host-a']))
            self.assertTrue(relay.flipped.wait(3))
            with self.assertRaises(ssl.SSLError): self.reply(s)
        self.assertTrue(eventually(lambda:self.online()==0))


def record_offsets(stream):
    i=0
    while i+5 <= len(stream):
        n=5+int.from_bytes(stream[i+3:i+5],'big')
        if i+n > len(stream): break
        yield i
        i+=n


if __name__=='__main__':
    unittest.main(verbosity=2)
