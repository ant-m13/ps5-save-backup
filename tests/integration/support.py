import http.cookiejar
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import time
import urllib.error
import urllib.request

ROOT = Path(__file__).resolve().parents[2]

def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]

class Service:
    def __init__(self, folder, source=None, port=None):
        self.folder = Path(folder)
        self.source = Path(source or self.folder / 'source')
        self.source.mkdir(parents=True, exist_ok=True)
        self.state = self.folder / 'state'
        self.port = port or free_port()
        self.url = f'http://127.0.0.1:{self.port}'
        self.log = self.folder / 'service.log'
        self.csrf = ''
        self.jar = http.cookiejar.CookieJar()
        self.client = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(self.jar))
        self.process = None

    def start(self, pair=True):
        self.output = self.log.open('w')
        self.process = subprocess.Popen([os.environ.get('SB_TEST_BINARY', str(ROOT / 'build/ps5-save-backup')), '--state', str(self.state), '--source', str(self.source), '--fixture', '--port', str(self.port)], stdout=self.output, stderr=self.output, env=os.environ.copy())
        for _ in range(200):
            if self.process.poll() is not None:
                raise RuntimeError(self.log.read_text())
            try:
                self.request('auth')
                break
            except (OSError, urllib.error.URLError):
                time.sleep(.05)
        else:
            raise RuntimeError('service did not start')
        if pair:
            content = self.log.read_text()
            key = re.search(r'Pairing key \(local console only\): ([a-f0-9]{64})', content)
            self.login({'pairing_key': key[1]} if key else {})
        return self

    def login(self, payload):
        result = self.request('auth/login', payload)
        self.csrf = result['csrf']

    def request(self, path, body=None, method=None, headers=None):
        h = {'Origin': self.url, 'X-CSRF-Token': self.csrf}
        if headers: h.update(headers)
        data = json.dumps(body).encode() if body is not None else None
        if data is not None: h['Content-Type'] = 'application/json'
        req = urllib.request.Request(self.url + '/api/v1/' + path, data=data, method=method, headers=h)
        with self.client.open(req, timeout=10) as r:
            return json.load(r)

    def wait(self, job, expected='complete', timeout=20):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            found = next((j for j in self.request('jobs') if j['id'] == job['id']), None)
            if found and found['state'] in ['complete', 'failed', 'blocked', 'partial', 'cancelled', 'retry_wait']:
                if expected is not None and found['state'] != expected:
                    diagnostics = '\n'.join(line for line in self.log.read_text().splitlines() if line.startswith('Synthetic '))
                    raise AssertionError(f'{found}\n{diagnostics}')
                return found
            time.sleep(.08)
        raise AssertionError(f'job timeout: {job}')

    def storage(self, path, **overrides):
        config = self.request('storage', {'name': 'Test destination', 'type': 'local', 'path': str(path), 'enabled': True, 'representation': 'inherit', **overrides})
        p = config['storage'][-1]
        self.wait(self.request('storage/test', {'provider': p['id']}))
        return p

    def setup(self, auth='none', password=''):
        return self.request('setup', {'auth': auth, 'password': password})

    def stop(self, kill=False):
        if self.process and self.process.poll() is None:
            (self.process.kill if kill else self.process.terminate)()
            self.process.wait(timeout=15)
        if hasattr(self, 'output'): self.output.close()
        self.process = None
