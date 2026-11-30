"""Isolated, synthetic protocol fixtures. Never used by the application at runtime."""
import base64
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import ssl
import subprocess
import threading
from urllib.parse import urlsplit, unquote, parse_qs, quote
from xml.sax.saxutils import escape

class NetworkFixture:
    def __init__(self, folder):
        self.root = Path(folder)
        self.root.mkdir(parents=True)
        self.certificate = self.root / 'ca.pem'
        key = self.root / 'key.pem'
        subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', str(key), '-out', str(self.certificate), '-days', '1', '-subj', '/CN=127.0.0.1', '-addext', 'subjectAltName=IP:127.0.0.1'], check=True, capture_output=True)
        owner = self
        self.transfer_auth = []
        self.events = []
        self.bad_token = False
        class Handler(BaseHTTPRequestHandler):
            protocol_version = 'HTTP/1.1'
            def log_message(self, *args): pass
            def handle(self):
                try: super().handle()
                except (ConnectionResetError, BrokenPipeError, ssl.SSLError): pass
            def reply(self, code, body=b'', kind='application/json'):
                owner.events.append((self.command, self.path, code))
                if not isinstance(body, bytes): body = json.dumps(body).encode()
                self.send_response(code)
                self.send_header('Content-Type', kind)
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                if self.command != 'HEAD': self.wfile.write(body)
            def locate(self, path):
                p = (owner.root / 'data' / path.lstrip('/')).resolve()
                if not p.is_relative_to((owner.root / 'data').resolve()): raise ValueError('fixture traversal')
                return p
            def auth(self, yandex):
                expected = 'OAuth test-token' if yandex else 'Basic ' + base64.b64encode(b'test:test-secret').decode()
                if owner.bad_token or self.headers.get('Authorization') != expected:
                    self.send_response(401); self.send_header('WWW-Authenticate', 'Basic realm="fixture"'); self.send_header('Content-Length', '0'); self.send_header('Connection', 'close'); self.end_headers(); self.close_connection = True; return False
                return True
            def do_HEAD(self): self.handle_request()
            def do_GET(self): self.handle_request()
            def do_PUT(self): self.handle_request()
            def do_POST(self): self.handle_request()
            def do_DELETE(self): self.handle_request()
            def do_MKCOL(self): self.handle_request()
            def do_MOVE(self): self.handle_request()
            def do_PROPFIND(self): self.handle_request()
            def handle_request(self):
                url = urlsplit(self.path); yandex = url.path.startswith('/v1/disk/')
                params = parse_qs(url.query)
                transfer = url.path.startswith('/v1/disk/transfer')
                if transfer:
                    owner.transfer_auth.append(self.headers.get('Authorization'))
                    p = self.locate(params['path'][0])
                    if self.command == 'PUT':
                        if p.exists(): self.reply(409); return
                        p.parent.mkdir(parents=True, exist_ok=True)
                        p.write_bytes(self.rfile.read(int(self.headers.get('Content-Length', '0')))); self.reply(201); return
                    self.reply(200, p.read_bytes(), 'application/octet-stream'); return
                if not self.auth(yandex): return
                if url.path == '/v1/disk/operation/1': self.reply(200, {'status': 'success'}); return
                name = params.get('path', [''])[0] if yandex else unquote(url.path)
                p = self.locate(name)
                if yandex and url.path.endswith('/upload'):
                    self.reply(200, {'href': owner.base + '/transfer/upload?path=' + quote(name), 'method': 'PUT'}); return
                if yandex and url.path.endswith('/download'):
                    if not p.is_file(): self.reply(404); return
                    self.reply(200, {'href': owner.base + '/transfer/download?path=' + quote(name), 'method': 'GET'}); return
                if (yandex and self.command == 'PUT') or self.command == 'MKCOL':
                    if p.exists(): self.reply(409 if yandex else 405); return
                    if not p.parent.exists(): self.reply(409); return
                    p.mkdir(); self.reply(201); return
                if (yandex and url.path.endswith('/move')) or self.command == 'MOVE':
                    source = self.locate(params['from'][0]) if yandex else p
                    dest = p if yandex else self.locate(unquote(urlsplit(self.headers['Destination']).path))
                    if dest.exists(): self.reply(409 if yandex else 412); return
                    source.rename(dest)
                    self.reply(202, {'href': owner.base + '/operation/1'}) if yandex else self.reply(201)
                    return
                if self.command == 'PUT' and not yandex:
                    if self.headers.get('If-None-Match') == '*' and p.exists(): self.reply(412); return
                    if not p.parent.exists(): self.reply(409); return
                    p.write_bytes(self.rfile.read(int(self.headers.get('Content-Length', '0')))); self.reply(201); return
                if not p.exists(): self.reply(404); return
                if self.command == 'DELETE':
                    p.unlink(); self.reply(204); return
                if self.command == 'PROPFIND':
                    elements = []
                    for f in [p, *sorted(p.iterdir())]:
                        href = '/' + f.relative_to(owner.root / 'data').as_posix() + ('/' if f.is_dir() else '')
                        collection = '<d:collection/>' if f.is_dir() else ''
                        elements.append(f'<d:response><d:href>{escape(href)}</d:href><d:propstat><d:prop><d:resourcetype>{collection}</d:resourcetype></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response>')
                    self.reply(207, ('<d:multistatus xmlns:d="DAV:">' + ''.join(elements) + '</d:multistatus>').encode(), 'application/xml'); return
                if yandex:
                    if p.is_dir():
                        start = int(params.get('offset', ['0'])[0]); limit = int(params.get('limit', ['128'])[0])
                        entries = [{'name': f.name, 'type': 'dir' if f.is_dir() else 'file', 'size': f.stat().st_size} for f in sorted(p.iterdir())]
                        self.reply(200, {'_embedded': {'items': entries[start:start+limit]}})
                    else: self.reply(200, {'type': 'file', 'size': p.stat().st_size})
                    return
                if self.command == 'PUT':
                    if self.headers.get('If-None-Match') == '*' and p.exists(): self.reply(412); return
                    p.write_bytes(self.rfile.read(int(self.headers.get('Content-Length', '0')))); self.reply(201); return
                if self.command in ('GET', 'HEAD') and p.is_file(): self.reply(200, p.read_bytes(), 'application/octet-stream'); return
                self.reply(405)
        (self.root / 'data').mkdir()
        # Configured Yandex root is provisioned by the fixture account.
        (self.root / 'data/PS5SaveBackup').mkdir()
        self.server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(self.certificate, key)
        self.server.socket = context.wrap_socket(self.server.socket, server_side=True)
        self.url = f'https://127.0.0.1:{self.server.server_port}'
        self.base = self.url + '/v1/disk'
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
    def close(self):
        self.server.shutdown(); self.server.server_close(); self.thread.join()
