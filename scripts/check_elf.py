#!/usr/bin/env python3
import pathlib
import struct
import sys

p = pathlib.Path(sys.argv[1])
b = p.read_bytes()
assert len(b) >= 64 and b[:4] == b'\x7fELF', 'ELF header missing'
assert b[4:6] == b'\x02\x01', 'Expected little-endian ELF64'
assert struct.unpack_from('<H', b, 18)[0] == 62, 'Expected AMD64'
assert struct.unpack_from('<H', b, 16)[0] in (2, 3), 'Expected executable payload'
assert b'PS5 SaveBackup' in b, 'Application assets not embedded'
print(f'{p}: ELF64 AMD64, {len(b):,} bytes; hardware NOT RUN')
