#!/usr/bin/env python3
"""Ship full corresponding source archives and build instructions with binary releases.

No source archive is executed. Checksums are pinned in third_party_sources.json.
This is intentionally a release prerequisite, not a best-effort download.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tarfile

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument('--output', type=Path, required=True)
parser.add_argument('--validate', action='store_true')
parser.add_argument('--fetch-only', action='store_true')
args = parser.parse_args()
sources = json.loads((root / 'third_party_sources.json').read_text())
lock = json.loads((root / 'dependencies.lock.json').read_text())
for name in ['libsmb2', 'libarchive', 'libxml2']:
    sources[name] = lock[name]
for name, record in sources.items():
    assert record['url'].startswith('https://') and len(record['sha256']) == 64, name
if args.validate:
    print(f'{len(sources)} corresponding-source inputs pinned')
    raise SystemExit(0)
cache = root / '.deps/corresponding-sources'
cache.mkdir(parents=True, exist_ok=True)
archives = []
for name, record in sources.items():
    filename = name + '-' + record['url'].rsplit('/', 1)[1]
    path = cache / filename
    if not path.exists():
        temp = path.with_suffix(path.suffix + '.pending')
        subprocess.run(['curl', '-fL', '--retry', '3', '--proto', '=https', '--proto-redir', '=https', '-o', str(temp), record['url']], check=True)
        temp.rename(path)
    with path.open('rb') as f:
        if hashlib.file_digest(f, 'sha256').hexdigest() != record['sha256']: raise SystemExit(f'{name}: source checksum mismatch')
    archives.append(path)
args.output.mkdir(parents=True, exist_ok=True)
if args.fetch_only:
    print(f'{len(archives)} corresponding-source archives verified')
    raise SystemExit(0)
version = (root / 'VERSION').read_text().strip()
archive = args.output / f'ps5-save-backup-{version}-corresponding-sources.tar.gz'
ca = args.output / 'ca-bundle.crt'
if not ca.exists(): ca = root / '.deps/opt/ps5-payload-sdk/target/user/homebrew/etc/ca-bundle.crt'
if not ca.exists() or hashlib.sha256(ca.read_bytes()).hexdigest() != lock['ca_bundle_sha256']:
    raise SystemExit('Exact embedded CA source bundle missing or invalid')
files = subprocess.check_output(['git', '-C', str(root), 'ls-files', '-z']).decode().split('\0')
with tarfile.open(archive, 'w:gz') as t:
    for name in files:
        if name: t.add(root / name, arcname='application/' + name, recursive=False)
    for path in archives: t.add(path, arcname='dependencies/' + path.name, recursive=False)
    t.add(ca, arcname='resources/ca-bundle.crt', recursive=False)
print(archive)
