import json
from pathlib import Path
import re
import sys
tag = sys.argv[1]
version = Path('VERSION').read_text().strip()
if not re.fullmatch(r'v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:-(alpha|beta)\.[1-9]\d*)?', tag): raise SystemExit('Invalid release tag')
if tag != 'v' + version: raise SystemExit('Tag does not match VERSION')
if '-' not in version:
    evidence = json.loads(Path('docs/hardware-acceptance.json').read_text())
    required = ['single_instance', 'original_backup', 'decrypted_backup', 'same_profile_restore', 'other_profile_restore', 'missing_slot', 'pfs_registration', 'in_game_load', 'all_storage_providers']
    if evidence.get('version') != version or any(evidence.get(k) is not True for k in required): raise SystemExit('Stable release blocked: hardware acceptance incomplete')
print('Release gate passed; this does not authorize creating or pushing a tag')
