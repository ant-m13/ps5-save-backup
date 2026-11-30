#!/usr/bin/env python3
"""Install pinned PS5 SDK/PacBrew locally; verify every downloaded byte first."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import tarfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
LOCK = json.loads((ROOT / 'dependencies.lock.json').read_text())
parser = argparse.ArgumentParser()
parser.add_argument('--host-smb', action='store_true')
args = parser.parse_args()
deps = ROOT / '.deps'
deps.mkdir(exist_ok=True)

def fetch(name, suffix):
    record = LOCK[name]
    path = deps / (name + suffix)
    if not path.exists():
        temp = path.with_suffix(path.suffix + '.pending')
        subprocess.run(['curl', '--fail', '--location', '--retry', '3', '--proto', '=https', '--proto-redir', '=https', '--output', str(temp), record['url']], check=True)
        temp.rename(path)
    with path.open('rb') as f: actual = hashlib.file_digest(f, 'sha256').hexdigest()
    if actual != record['sha256']: raise SystemExit(f'{name}: SHA-256 mismatch; refusing extraction')
    return path

def safe_name(name):
    p = PurePosixPath(name)
    if p.is_absolute() or '..' in p.parts: raise SystemExit(f'Unsafe archive member: {name}')

if args.host_smb:
    source_archive = fetch('libsmb2', '.tar.gz')
    with tarfile.open(source_archive) as t:
        for m in t.getmembers(): safe_name(m.name)
        t.extractall(deps, filter='data')
    source = deps / 'libsmb2-libsmb2-6.2'
    target = deps / 'host'
    subprocess.run(['cmake', '-S', str(source), '-B', str(deps / 'host-smb-build'), '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_SHARED_LIBS=OFF', '-DENABLE_LIBKRB5=OFF', '-DENABLE_EXAMPLES=OFF', f'-DCMAKE_INSTALL_PREFIX={target}'], check=True)
    subprocess.run(['cmake', '--build', str(deps / 'host-smb-build'), '-j2'], check=True)
    subprocess.run(['cmake', '--install', str(deps / 'host-smb-build')], check=True)
else:
    sdk_archive = fetch('sdk', '.zip')
    pacbrew_archive = fetch('pacbrew', '.tar.gz')
    marker = deps / 'toolchain-verified.json'
    if not marker.exists() or json.loads(marker.read_text()) != LOCK:
        with tarfile.open(pacbrew_archive) as t:
            for m in t.getmembers():
                safe_name(m.name)
                if not m.name.startswith('opt/ps5-payload-sdk'): raise SystemExit('Unexpected PacBrew root')
                if m.issym() and PurePosixPath(m.linkname).is_absolute(): raise SystemExit('Absolute dependency symlink')
            t.extractall(deps, filter='data')
        with zipfile.ZipFile(sdk_archive) as z:
            for m in z.infolist(): safe_name(m.filename)
            z.extractall(deps / 'opt')
            for m in z.infolist():
                mode = (m.external_attr >> 16) & 0o777
                if mode: (deps / 'opt' / m.filename).chmod(mode)
        marker.write_text(json.dumps(LOCK))
    sdk = deps / 'opt/ps5-payload-sdk'
    ca = sdk / 'target/user/homebrew/etc/ca-bundle.crt'
    if hashlib.sha256(ca.read_bytes()).hexdigest() != LOCK['ca_bundle_sha256']: raise SystemExit('CA bundle hash mismatch')
    print(f'SDK={sdk}\nCA={ca}')
