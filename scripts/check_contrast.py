"""Chosen flat semantic pairs; this is not a complete accessibility audit."""
from pathlib import Path
import re

def luminance(value):
    if len(value) == 4: value = '#' + ''.join(c * 2 for c in value[1:])
    rgb = [int(value[i:i+2], 16) / 255 for i in (1, 3, 5)]
    rgb = [v / 12.92 if v <= .04045 else ((v + .055) / 1.055) ** 2.4 for v in rgb]
    return sum(v * weight for v, weight in zip(rgb, [.2126, .7152, .0722]))

css = (Path(__file__).resolve().parents[1] / 'web/style.css').read_text()
pairs = {}
for theme, pattern in [('light', r':root\{([^}]+)\}'), ('dark', r':root\[data-theme=dark\]\{([^}]+)\}')]:
    declarations = re.search(pattern, css)[1]
    colors = dict(re.findall(r'--([a-z-]+):(#[a-fA-F0-9]+)', declarations))
    for label, foreground, background in [('text', 'text', 'bg'), ('muted', 'muted', 'bg'), ('action', 'on-accent', 'accent'), ('warning', 'warning', 'warning-bg')]:
        pairs[theme + ' ' + label] = (colors[foreground], colors[background])
for name, colors in pairs.items():
    a, b = sorted(map(luminance, colors))
    ratio = (b + .05) / (a + .05)
    assert ratio >= 4.5, (name, ratio)
    print(f'{name}: {ratio:.2f}:1')
