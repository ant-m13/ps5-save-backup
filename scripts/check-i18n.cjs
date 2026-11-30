const fs = require('node:fs');
const en = JSON.parse(fs.readFileSync('web/i18n/en.json', 'utf8'));
const ru = JSON.parse(fs.readFileSync('web/i18n/ru.json', 'utf8'));
if (JSON.stringify(Object.keys(en).sort()) !== JSON.stringify(Object.keys(ru).sort())) throw Error('Dictionary keys differ');
const html = fs.readFileSync('web/index.html', 'utf8');
for (const match of html.matchAll(/data-i18n="([^"]+)"/g)) if (!en[match[1]]) throw Error(`Missing key ${match[1]}`);
console.log(`${Object.keys(en).length} RU/EN keys; HTML references complete`);
