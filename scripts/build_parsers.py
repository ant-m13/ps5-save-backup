#!/usr/bin/env python3
"""Replace PacBrew's old archive/XML parsers with current pinned security releases."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import subprocess
import tarfile

root = Path(__file__).resolve().parents[1]
deps = root / '.deps'
deps.mkdir(exist_ok=True)
lock = json.loads((root / 'dependencies.lock.json').read_text())
parser = argparse.ArgumentParser()
parser.add_argument('--sdk', type=Path)
args = parser.parse_args()
target = deps / ('parsers-ps5' if args.sdk else 'host')

options = {
    'libxml2': ['-DLIBXML2_WITH_PYTHON=OFF', '-DLIBXML2_WITH_PROGRAMS=OFF', '-DLIBXML2_WITH_TESTS=OFF', '-DLIBXML2_WITH_HTTP=OFF', '-DLIBXML2_WITH_FTP=OFF', '-DLIBXML2_WITH_ICONV=ON', '-DLIBXML2_WITH_ZLIB=OFF', '-DLIBXML2_WITH_LZMA=OFF'],
    # ZIP-level encryption is rejected; authenticated archive encryption and SHA-256
    # use our OpenSSL module. Disable unused libarchive crypto backends.
    'libarchive': ['-DENABLE_TEST=OFF', '-DENABLE_TAR=OFF', '-DENABLE_CPIO=OFF', '-DENABLE_CAT=OFF', '-DENABLE_UNZIP=OFF', '-DENABLE_ACL=OFF', '-DENABLE_XATTR=OFF', '-DENABLE_CNG=OFF', '-DENABLE_MBEDTLS=OFF', '-DENABLE_NETTLE=OFF', '-DENABLE_OPENSSL=OFF', '-DENABLE_LIBB2=OFF', '-DENABLE_LIBXML2=OFF', '-DENABLE_EXPAT=OFF', '-DENABLE_BZip2=OFF', '-DENABLE_LZMA=OFF', '-DENABLE_ZSTD=OFF', '-DENABLE_LZ4=OFF', '-DENABLE_ZLIB=ON'],
}
for name, flags in options.items():
    record = lock[name]
    download = deps / f'{name}-{record["version"]}.tar.xz'
    if not download.exists():
        subprocess.run(['curl', '-fL', '--retry', '3', '--proto', '=https', '--proto-redir', '=https', '-o', str(download), record['url']], check=True)
    with download.open('rb') as f:
        if hashlib.file_digest(f, 'sha256').hexdigest() != record['sha256']: raise SystemExit(f'{name}: checksum mismatch')
    source = deps / f'{name}-{record["version"]}'
    if not source.exists():
        with tarfile.open(download) as t:
            for m in t.getmembers():
                if PurePosixPath(m.name).is_absolute() or '..' in PurePosixPath(m.name).parts: raise SystemExit('Unsafe source archive')
            t.extractall(deps, filter='data')
    build = deps / (name + ('-ps5-build' if args.sdk else '-host-build'))
    command = ['cmake', '-S', str(source), '-B', str(build), '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_SHARED_LIBS=OFF', f'-DCMAKE_INSTALL_PREFIX={target}', *flags]
    if args.sdk:
        command += [f'-DCMAKE_TOOLCHAIN_FILE={args.sdk.resolve()}/toolchain/prospero.cmake', '-DCMAKE_PREFIX_PATH=/user/homebrew']
    subprocess.run(command, check=True)
    subprocess.run(['cmake', '--build', str(build), '-j2'], check=True)
    subprocess.run(['cmake', '--install', str(build)], check=True)
print(f'Parsers installed: {target}')
