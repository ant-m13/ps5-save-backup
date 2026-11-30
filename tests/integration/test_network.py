import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import threading
import time
import unittest
from support import Service, free_port
from servers import NetworkFixture

class NetworkTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='savebackup-network-')
        self.root = Path(self.tmp.name)
        self.network = NetworkFixture(self.root / 'network')
        self.s = Service(self.root)
        slot = self.s.source / 'user1/PPSA12345/slot1'
        slot.mkdir(parents=True)
        (slot / 'прогресс.dat').write_bytes(b'network-fixture-' * 50000)

    def tearDown(self):
        if any(test is self and info for test, info in self._outcome.result.failures):
            print('Synthetic fixture events:', self.network.events[-8:])
            for p in (self.s.state / 'staging').glob('*.zip'):
                import zipfile
                with zipfile.ZipFile(p) as z: print('Synthetic manifest diagnostic:', repr(z.read('manifest.json')[420:510]))
        self.s.stop(); self.network.close(); self.tmp.cleanup()
        os.environ.pop('SB_TEST_YANDEX_BASE', None)

    def exercise(self, **config):
        self.s.start()
        p = self.s.storage(self.root / 'unused', **config)
        self.s.request('settings', {'startup': False}, 'PUT'); self.s.setup()
        self.s.wait(self.s.request('backup', {'mode': 'all'}), timeout=40)
        backups = self.s.request('backups')
        self.assertEqual(len(backups), 2)
        self.s.wait(self.s.request('verify', {}), timeout=40)
        b = backups[0]
        self.s.wait(self.s.request('restore', {'id': b['id'], 'provider': p['id'], 'representation': b['representation'], 'target_user': 'user2', 'confirm': True, 'confirm_rebind': True}), timeout=40)
        self.assertEqual((self.s.source / 'user2/PPSA12345/slot1/прогресс.dat').read_bytes(), b'network-fixture-' * 50000)
        self.s.stop(); (self.s.state / 'state.db').unlink(); self.s.start()
        self.s.wait(self.s.request('reindex', {}), timeout=40)
        self.assertEqual(len(self.s.request('backups')), 2)

    def test_webdav_https(self):
        self.exercise(type='webdav', url=self.network.url, username='test', password='test-secret', custom_ca=str(self.network.certificate))

    def test_yandex_rest_temporary_urls_and_async_move(self):
        if not os.environ.get('SB_TEST_BINARY'): self.skipTest('requires make network-test instrumented host binary')
        os.environ['SB_TEST_YANDEX_BASE'] = self.network.base
        self.exercise(type='yandex', folder='PS5SaveBackup', token='test-token', custom_ca=str(self.network.certificate))
        self.assertTrue(self.network.transfer_auth)
        self.assertTrue(all(v is None for v in self.network.transfer_auth), 'OAuth token leaked to temporary transfer URL')

    def test_tls_refusal_preserves_source(self):
        self.s.start()
        cfg = self.s.request('storage', {'name': 'Untrusted TLS', 'type': 'webdav', 'url': self.network.url, 'username': 'test', 'password': 'test-secret'})
        job = self.s.wait(self.s.request('storage/test', {'provider': cfg['storage'][0]['id']}), expected='failed')
        self.assertEqual(job['code'], 'tls_validation')
        self.assertFalse(self.s.request('settings')['storage'][0]['tested'])

    def test_ftp(self):
        try:
            from pyftpdlib.authorizers import DummyAuthorizer
            from pyftpdlib.handlers import FTPHandler
            from pyftpdlib.servers import FTPServer
        except ImportError:
            self.skipTest('install python3-pyftpdlib')
        folder = self.root / 'ftp'; folder.mkdir()
        import logging
        logging.disable(logging.CRITICAL)
        authorizer = DummyAuthorizer(); authorizer.add_user('test', 'test-secret', str(folder), perm='elradfmwMT')
        class Handler(FTPHandler): pass
        Handler.authorizer = authorizer
        server = FTPServer(('127.0.0.1', 0), Handler)
        port = server.socket.getsockname()[1]
        thread = threading.Thread(target=server.serve_forever, kwargs={'timeout': .1}, daemon=True); thread.start()
        try: self.exercise(type='ftp', url=f'ftp://127.0.0.1:{port}/', username='test', password='test-secret')
        finally: server.close_all(); thread.join(timeout=2)

    def test_smb_signing_and_encryption(self):
        if os.geteuid() or not shutil.which('smbd'): self.skipTest('isolated Samba fixture needs root and smbd')
        folder = self.root / 'smb'; folder.mkdir()
        port = free_port(); conf = self.root / 'smb.conf'
        private = self.root / 'samba-private'; private.mkdir()
        conf.write_text(f'''[global]
workgroup = WORKGROUP
server role = standalone server
security = user
map to guest = Never
interfaces = 127.0.0.1
bind interfaces only = yes
smb ports = {port}
server min protocol = SMB2_02
server signing = mandatory
server smb encrypt = required
passdb backend = tdbsam:{private}/passdb.tdb
private dir = {private}
lock directory = {private}
state directory = {private}
cache directory = {private}
pid directory = {private}
ncalrpc dir = {private}/ncalrpc
log file = {private}/log.%m
[backup]
path = {folder}
read only = no
valid users = root
''')
        subprocess.run(['smbpasswd', '-s', '-a', 'root', '-c', str(conf)], input=b'test-secret\ntest-secret\n', check=True, capture_output=True)
        output = (private / 'debug.txt').open('w')
        proc = subprocess.Popen(['smbd', '--foreground', '--no-process-group', '--debug-stdout', '-d', '3', '--configfile', str(conf)], stdin=subprocess.PIPE, stdout=output, stderr=output, start_new_session=True)
        try:
            for _ in range(100):
                try:
                    with socket.create_connection(('127.0.0.1', port), timeout=.1): break
                except OSError: time.sleep(.05)
            if proc.poll() is not None: raise RuntimeError('Samba exited: ' + (private / 'debug.txt').read_text())
            try: self.exercise(type='smb', host=f'127.0.0.1:{port}', share='backup', username='root', password='test-secret', encryption=True)
            except Exception:
                print('Synthetic Samba debug:', (private / 'debug.txt').read_text()); raise
        finally:
            proc.terminate(); proc.wait(timeout=10); proc.stdin.close(); output.close()

    def test_ftps_requires_control_and_data_tls(self):
        try:
            from pyftpdlib.authorizers import DummyAuthorizer
            from pyftpdlib.handlers import TLS_FTPHandler
            from pyftpdlib.servers import FTPServer
        except ImportError:
            self.skipTest('install python3-pyftpdlib and python3-openssl')
        import logging
        logging.disable(logging.CRITICAL)
        folder = self.root / 'ftps'; folder.mkdir()
        authorizer = DummyAuthorizer(); authorizer.add_user('test', 'test-secret', str(folder), perm='elradfmwMT')
        class Handler(TLS_FTPHandler): pass
        Handler.authorizer = authorizer
        Handler.certfile = str(self.network.certificate)
        Handler.keyfile = str(self.network.root / 'key.pem')
        Handler.tls_control_required = True
        Handler.tls_data_required = True
        server = FTPServer(('127.0.0.1', 0), Handler)
        port = server.socket.getsockname()[1]
        thread = threading.Thread(target=server.serve_forever, kwargs={'timeout': .1}, daemon=True); thread.start()
        try:
            self.exercise(type='ftps', url=f'ftp://127.0.0.1:{port}/', username='test', password='test-secret', custom_ca=str(self.network.certificate))
        finally:
            server.close_all(); thread.join(timeout=2)

if __name__ == '__main__': unittest.main()
