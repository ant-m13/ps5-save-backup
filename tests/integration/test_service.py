import hashlib
import json
from pathlib import Path
import socket
import subprocess
import tempfile
import unittest
import urllib.error
import zipfile
import sqlite3
import time
from support import Service, ROOT, free_port

class ServiceTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='savebackup-integration-')
        self.root = Path(self.tmp.name)
        self.s = Service(self.root)
        self.slot = self.s.source / 'user1/PPSA12345/slot1'
        self.slot.mkdir(parents=True)
        (self.slot / 'progress.dat').write_bytes(b'level=42\n' * 10000)
        self.s.start()

    def tearDown(self):
        self.s.stop()
        self.tmp.cleanup()

    def test_pairing_and_http_security(self):
        with self.assertRaises(urllib.error.HTTPError) as e:
            self.s.request('settings', {}, headers={'X-CSRF-Token': 'bad'})
        self.assertEqual(e.exception.code, 403)
        with self.assertRaises(urllib.error.HTTPError):
            self.s.request('status', headers={'Host': 'attacker.example'})
        with self.assertRaises(urllib.error.HTTPError):
            self.s.request('settings', {}, headers={'Origin': 'http://attacker.example'})
        with self.assertRaises(urllib.error.HTTPError):
            self.s.setup()
        with socket.create_connection(('127.0.0.1', self.s.port)) as conn:
            conn.sendall(f'POST /api/v1/settings HTTP/1.1\r\nHost: 127.0.0.1:{self.s.port}\r\nContent-Length: 0\r\nContent-Length: 3\r\n\r\n'.encode())
            self.assertIn(b'400', conn.recv(4096).split(b'\r\n')[0])

    def test_backup_verify_restore_reindex(self):
        p = self.s.storage(self.root / 'destination')
        self.s.request('settings', {'startup': False}, 'PUT')
        self.s.setup()
        self.s.wait(self.s.request('backup', {'mode': 'all'}))
        backups = self.s.request('backups')
        self.assertEqual(len(backups), 2)
        self.assertEqual(len({b['id'] for b in backups}), 1)
        for b in backups:
            archive = self.root / 'destination' / b['key']
            self.assertEqual(hashlib.sha256(archive.read_bytes()).hexdigest(), b['sha256'])
            self.assertTrue(Path(str(archive) + '.commit.json').is_file())
            with zipfile.ZipFile(archive) as z:
                self.assertEqual(z.read('data/progress.dat'), (self.slot / 'progress.dat').read_bytes())
                self.assertEqual(json.loads(z.read('manifest.json'))['title_id'], 'PPSA12345')
        self.s.wait(self.s.request('backup', {'mode': 'changed'}))
        self.assertEqual(len(self.s.request('backups')), 2)
        self.s.wait(self.s.request('verify', {}))
        (self.slot / 'progress.dat').write_text('changed game progress')
        b = backups[0]
        self.s.wait(self.s.request('restore', {'id': b['id'], 'provider': p['id'], 'representation': b['representation'], 'target_user': 'user1', 'confirm': True}))
        self.assertEqual((self.slot / 'progress.dat').read_bytes(), b'level=42\n' * 10000)
        self.assertTrue(list((self.s.state / 'staging').glob('safety-*.zip')))
        self.s.stop(kill=True)
        (self.s.state / 'state.db').unlink()
        self.s.start()
        self.assertFalse(self.s.request('backups'))
        self.s.wait(self.s.request('reindex', {}))
        self.assertEqual(len(self.s.request('backups')), 2)

    def test_second_instance_port_and_crash(self):
        before = (self.s.state / 'config.json').read_bytes()
        result = subprocess.run([str(ROOT / 'build/ps5-save-backup'), '--state', str(self.s.state), '--port', str(free_port())], capture_output=True)
        self.assertEqual(result.returncode, 3)
        self.assertEqual((self.s.state / 'config.json').read_bytes(), before)
        self.assertEqual(self.s.request('status')['state'], 'running')
        self.s.stop(kill=True)
        self.s.start()
        self.assertEqual(self.s.request('status')['state'], 'running')
        state = self.root / 'conflict'
        result = subprocess.run([str(ROOT / 'build/ps5-save-backup'), '--state', str(state), '--port', str(self.s.port)], capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b'http_port_conflict', result.stderr)

    def test_bad_password_export_and_encrypted_archive(self):
        self.s.storage(self.root / 'encrypted', archive_password='archive-test-secret')
        self.s.request('settings', {'startup': False}, 'PUT')
        self.s.setup('password', 'interface-test-secret')
        export = self.s.request('export')
        self.assertNotIn('archive-test-secret', json.dumps(export))
        self.assertNotIn('interface-test-secret', json.dumps(export))
        self.assertNotIn('password_hash', json.dumps(export))
        self.s.wait(self.s.request('backup', {'mode': 'all'}))
        backups = self.s.request('backups')
        self.assertTrue(all(b['key'].endswith('.sbe') for b in backups))
        (self.slot / 'progress.dat').write_text('new')
        b = backups[0]
        self.s.wait(self.s.request('restore', {'id': b['id'], 'provider': b['provider'], 'representation': b['representation'], 'target_user': 'user1', 'confirm': True}))
        self.assertEqual((self.slot / 'progress.dat').read_bytes(), b'level=42\n' * 10000)
        self.s.request('auth/logout', {})
        with self.assertRaises(urllib.error.HTTPError): self.s.request('settings')

    def test_missing_target_cross_profile_and_active_game(self):
        p = self.s.storage(self.root / 'destination')
        self.s.request('settings', {'startup': False}, 'PUT')
        self.s.setup()
        self.s.wait(self.s.request('backup', {'mode': 'all'}))
        b = self.s.request('backups')[0]
        request = {'id': b['id'], 'provider': p['id'], 'representation': b['representation'], 'target_user': 'user2', 'confirm': True}
        failed = self.s.wait(self.s.request('restore', request), expected='failed')
        self.assertEqual(failed['code'], 'rebind_confirmation')
        self.s.wait(self.s.request('restore', {**request, 'confirm_rebind': True}))
        self.assertEqual((self.s.source / 'user2/PPSA12345/slot1/progress.dat').read_bytes(), (self.slot / 'progress.dat').read_bytes())
        (self.s.source / '.active-game').touch()
        job = self.s.wait(self.s.request('backup', {'mode': 'all'}), expected='retry_wait')
        self.assertEqual(job['code'], 'game_active')

    def test_pin_rotation_and_pin_recovery(self):
        self.s.storage(self.root / 'destination')
        self.s.request('settings', {'startup': False, 'history': 1}, 'PUT'); self.s.setup()
        self.s.wait(self.s.request('backup', {'mode': 'all'}))
        old = self.s.request('backups')[0]
        self.s.wait(self.s.request('pin', {'id': old['id'], 'provider': old['provider'], 'pinned': True}))
        self.assertTrue(all(b['pinned'] for b in self.s.request('backups')))
        time.sleep(1.1); (self.slot / 'progress.dat').write_text('second version')
        self.s.wait(self.s.request('backup', {'mode': 'all'}))
        self.assertEqual(len(self.s.request('backups')), 4, 'Pinned version must survive the limit')
        self.s.stop(); (self.s.state / 'state.db').unlink(); self.s.start()
        self.s.wait(self.s.request('reindex', {}))
        self.assertTrue(all(b['pinned'] for b in self.s.request('backups') if b['id'] == old['id']))
        self.s.wait(self.s.request('pin', {'id': old['id'], 'provider': old['provider'], 'pinned': False}))
        time.sleep(1.1); (self.slot / 'progress.dat').write_text('third version')
        self.s.wait(self.s.request('backup', {'mode': 'all'}))
        self.assertEqual(len(self.s.request('backups')), 2)
        self.assertEqual(len(list((self.root / 'destination').rglob('*.zip'))), 2)

    def test_usb_marker_rejects_replacement_drive(self):
        drive = self.root / 'usb'; drive.mkdir()
        self.s.storage(drive, type='usb')
        self.s.request('settings', {'startup': False}, 'PUT'); self.s.setup()
        self.s.wait(self.s.request('backup', {'mode': 'all'}))
        (drive / '.ps5-savebackup-volume.json').write_text('{"id":"another-volume"}')
        result = self.s.wait(self.s.request('backup', {'mode': 'all'}), expected='failed')
        self.assertEqual(result['code'], 'usb_identity')

    def test_import_preview_preserves_identity_and_requires_confirmation(self):
        self.s.storage(self.root / 'destination'); self.s.request('settings', {'startup': False}, 'PUT'); self.s.setup()
        before = self.s.request('settings')
        exported = self.s.request('export')
        exported['device_id'] = 'different-console'
        preview = self.s.request('import/preview', {'config': exported})
        self.assertEqual(self.s.request('settings'), before)
        self.assertEqual(preview['settings']['device_id'], before['device_id'])
        self.assertFalse(preview['settings']['storage'], 'Local paths must not transfer')
        with self.assertRaises(urllib.error.HTTPError):
            self.s.request('import/confirm', {'token': preview['token'], 'confirm': False})
        result = self.s.request('import/confirm', {'token': preview['token'], 'confirm': True})
        self.assertFalse(result['setup_complete']); self.assertTrue(result['paused'])

    def test_interrupted_restore_rolls_back_before_service_operations(self):
        self.s.stop(kill=True)
        job = 'recoveryfixture'
        previous = self.slot.parent / ('.sb-previous-' + job)
        self.slot.rename(previous)
        request = {'target': str(self.slot), 'previous': str(previous), 'prepared': str(self.slot.parent / ('.sb-prepared-' + job)), 'existed': True}
        with sqlite3.connect(self.s.state / 'state.db') as db:
            db.execute('INSERT INTO restores(id,phase,request,safety) VALUES(?,?,?,?)', (job, 'old_moved', json.dumps(request), 'preserved-safety'))
        self.s.start()
        self.assertEqual((self.slot / 'progress.dat').read_bytes(), b'level=42\n' * 10000)
        self.assertFalse(previous.exists())
        with sqlite3.connect(self.s.state / 'state.db') as db:
            self.assertEqual(db.execute('SELECT phase FROM restores WHERE id=?', (job,)).fetchone()[0], 'rolled_back')

    def test_malformed_selections_do_not_crash_worker(self):
        for value in [123, {'id': 'bad'}, [None], ['../bad']]:
            with self.assertRaises(urllib.error.HTTPError): self.s.request('backup', {'providers': value})
        self.assertEqual(self.s.request('status')['state'], 'running')

if __name__ == '__main__': unittest.main()
