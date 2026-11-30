#!/usr/bin/env python3
"""Run the actual host service with disposable synthetic saves for Playwright/manual review."""
import argparse
from pathlib import Path
import signal
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tests/integration'))
from support import Service

parser = argparse.ArgumentParser()
parser.add_argument('--port', type=int, default=18083)
args = parser.parse_args()

def stop(*_): raise SystemExit(0)
signal.signal(signal.SIGTERM, stop)
signal.signal(signal.SIGINT, stop)
with tempfile.TemporaryDirectory(prefix='savebackup-preview-') as tmp:
    service = Service(tmp, port=args.port)
    for user, title, slot in [('profile_01', 'PPSA12345', 'Campaign'), ('profile_02', 'PPSA67890', 'World_01'), ('profile_02', 'PPSA12345', 'Campaign_B')]:
        path = service.source / user / title / slot
        path.mkdir(parents=True)
        (path / 'progress.dat').write_bytes(b'SYNTHETIC TEST FIXTURE\n' * 100)
    try:
        service.start()
        service.storage(Path(tmp) / 'local-backups', name='Local / Test fixture')
        service.request('settings', {'startup': False, 'device_name': 'PS5 / Synthetic preview'}, 'PUT')
        service.setup()
        service.wait(service.request('backup', {'mode': 'all'}))
        print(f'Synthetic UI preview ready: {service.url}', flush=True)
        while service.process.poll() is None: time.sleep(.5)
    finally:
        service.stop()
