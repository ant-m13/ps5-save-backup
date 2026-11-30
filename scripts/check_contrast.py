"""Check semantic flat color pairs in both themes and both interface styles."""
from pathlib import Path
import re


def luminance(value):
    if len(value) == 4:
        value = '#' + ''.join(c * 2 for c in value[1:])
    rgb = [int(value[i:i + 2], 16) / 255 for i in (1, 3, 5)]
    rgb = [v / 12.92 if v <= .04045 else ((v + .055) / 1.055) ** 2.4 for v in rgb]
    return sum(v * weight for v, weight in zip(rgb, [.2126, .7152, .0722]))


css = (Path(__file__).resolve().parents[1] / 'web/style.css').read_text()
selectors = {
    'gaming light': ':root',
    'gaming dark': ':root[data-theme=dark]',
    'simple light': ':root[data-style=simple]',
    'simple dark': ':root[data-style=simple][data-theme=dark]',
}
for name, selector in selectors.items():
    declarations = re.search(re.escape(selector) + r'\{([^}]+)\}', css)[1]
    colors = dict(re.findall(r'--([a-z-]+):(#[a-fA-F0-9]+)', declarations))
    for label, fg, bg in [('text', 'text', 'bg'), ('muted', 'muted', 'bg'),
                          ('action', 'on-accent', 'accent'), ('warning', 'warning', 'warning-bg'),
                          ('surface', 'text', 'surface'), ('danger', 'on-danger', 'danger')]:
        a, b = sorted(map(luminance, [colors[fg], colors[bg]]))
        ratio = (b + .05) / (a + .05)
        assert ratio >= 4.5, (name, label, ratio)
        print(f'{name} {label}: {ratio:.2f}:1')
