from pathlib import Path
text = Path('CHANGELOG.md').read_text()
version = Path('VERSION').read_text().strip()
section = text.split('## ' + version, 1)[1].split('\n## ', 1)[0].strip()
print(section)
