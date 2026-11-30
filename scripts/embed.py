#!/usr/bin/env python3
"""Embed first-party UI and a verified Mozilla CA bundle; no generated files in Git."""
import pathlib
import sys

root = pathlib.Path(__file__).resolve().parent.parent
out = root / 'build' / 'generated'
out.mkdir(parents=True, exist_ok=True)
files = [('index', root / 'web/index.html'), ('ui_script', root / 'web/app.js'), ('icons', root / 'web/icons.svg'),
         ('style', root / 'web/style.css'), ('en', root / 'web/i18n/en.json'),
         ('ru', root / 'web/i18n/ru.json'), ('ca', pathlib.Path(sys.argv[1]))]
header = '#ifndef SB_ASSETS_H\n#define SB_ASSETS_H\n#include <stddef.h>\n'
source = '#include "assets.h"\n'
for name, path in files:
    data = path.read_bytes()
    header += f'extern const unsigned char sb_{name}[];\nextern const size_t sb_{name}_size;\n'
    source += f'const unsigned char sb_{name}[] = {{\n'
    source += '\n'.join(','.join(str(v) for v in data[i:i + 24]) + ',' for i in range(0, len(data), 24))
    source += f'0}};\nconst size_t sb_{name}_size = {len(data)};\n'
(out / 'assets.h').write_text(header + '#endif\n')
(out / 'assets.c').write_text(source)
