'use strict';
const $ = (s, p = document) => p.querySelector(s);
const $$ = (s, p = document) => [...p.querySelectorAll(s)];
const state = { dict: {}, config: null, status: null, games: [], jobs: [], backups: [], csrf: '', auth: null, busy: false,
  users: new Set(), gameChoices: new Map(), selectionSignature: '', archiveSignature: '', restoreStep: 'game', restoreTitle: '', restorePair: null, targetUser: '' };
const t = key => state.dict[key] || key;
function text(tag, content, cls) { const e = document.createElement(tag); e.textContent = content; if (cls) e.className = cls; return e; }
function icon(name, cls = 'icon') { const e = document.createElementNS('http://www.w3.org/2000/svg', 'svg'); e.setAttribute('class', cls); e.setAttribute('aria-hidden', 'true'); const use = document.createElementNS(e.namespaceURI, 'use'); use.setAttribute('href', `/icons.svg#${name}`); e.append(use); return e; }
function translate() {
  $$('[data-i18n]').forEach(e => { e.textContent = t(e.dataset.i18n); });
  $$('[data-placeholder]').forEach(e => { e.placeholder = t(e.dataset.placeholder); });
  $('#navigation').ariaLabel = t('navigation'); $('#restore-steps').ariaLabel = t('restoreSteps');
  $('#language-trigger').ariaLabel = t('language'); $('#theme-trigger').ariaLabel = t('theme');
  $('#language-short').textContent = document.documentElement.lang.toUpperCase(); updateFormatHelp();
}
async function language(value) {
  const lang = value === 'auto' ? (navigator.language.startsWith('ru') ? 'ru' : 'en') : value;
  state.dict = await (await fetch(`/i18n/${lang}.json`)).json(); document.documentElement.lang = lang;
  localStorage.setItem('language', value); translate(); if (state.config) render();
}
function theme(value) {
  if (value === 'system') delete document.documentElement.dataset.theme; else document.documentElement.dataset.theme = value;
  localStorage.setItem('theme', value); $('#theme-icon').setAttribute('href', `/icons.svg#${value === 'light' ? 'sun' : value === 'dark' ? 'moon' : 'system'}`); $('#theme-trigger').title = `${t('theme')}: ${t(value)}`;
}
function style(value) { document.documentElement.dataset.style = value; localStorage.setItem('ui_style', value); }
function syncAppearance() {
  $('#settings-language').value = localStorage.getItem('language') || 'auto'; $('#settings-theme').value = localStorage.getItem('theme') || 'dark'; $('#settings-style').value = localStorage.getItem('ui_style') || 'gaming';
  for (const e of $$('[data-language-choice]')) e.setAttribute('aria-pressed', String(e.dataset.languageChoice === $('#settings-language').value));
  for (const e of $$('[data-theme-choice]')) e.setAttribute('aria-pressed', String(e.dataset.themeChoice === $('#settings-theme').value));
}
async function preference(key, value) { if (key === 'language') await language(value); else if (key === 'theme') theme(value); else style(value); syncAppearance(); if (state.config) { await api('settings', { [key]: value }, 'PUT'); state.config[key] = value; } }
function notify(message, error = false) { const n = $('#notice'); n.textContent = message; n.hidden = false; n.setAttribute('role', error ? 'alert' : 'status'); }
async function api(path, data, method) {
  const options = { method: method || (data === undefined ? 'GET' : 'POST'), headers: {} };
  if (data !== undefined) { options.body = JSON.stringify(data); options.headers['Content-Type'] = 'application/json'; options.headers['X-CSRF-Token'] = state.csrf; }
  const response = await fetch(`/api/v1/${path}`, options); const result = await response.json();
  if (!response.ok) { const key = `error_${result.error}`; const error = new Error(t(key) === key ? `${t('operationFailed')} (${result.error})` : t(key)); error.code = result.error; throw error; } return result;
}
function tab(name) { $$('.section').forEach(e => { e.hidden = e.id !== name; }); $$('[data-tab]').forEach(e => { const active = e.dataset.tab === name; e.classList.toggle('active', active); if (active) e.setAttribute('aria-current', 'page'); else e.removeAttribute('aria-current'); }); }
function empty(parent, key) { parent.replaceChildren(text('p', t(key), 'empty')); }
function button(label, handler, cls = 'secondary') { const b = text('button', t(label), cls); b.dataset.i18n = label; b.type = 'button'; b.addEventListener('click', () => Promise.resolve().then(handler).catch(e => notify(e.message, true))); return b; }
function choice(parent, value, label, name, checked = true) { const l = text('label', '', 'choice'); const c = document.createElement('input'); c.type = 'checkbox'; c.name = name; c.value = value; c.checked = checked; l.append(c, text('span', label)); parent.append(l); return c; }
function fillSettings() { const f = $('#settings-form'); for (const e of f.elements) if (e.name && state.config[e.name] !== undefined) { if (e.type === 'checkbox') e.checked = state.config[e.name]; else e.value = state.config[e.name]; } syncAppearance(); updateFormatHelp(); }
const pairKey = (user, title) => JSON.stringify([user, title]);
const userName = user => state.games.find(g => g.user === user)?.user_name || `${t('profile')} ${user}`;
const gameName = (title, manifest = {}) => state.games.find(g => g.title === title)?.title_name || manifest.title_name || title;
function gameGroups() { const groups = new Map(); for (const g of state.games) { const key = pairKey(g.user, g.title); if (!groups.has(key)) groups.set(key, { ...g, key, slots: [] }); groups.get(key).slots.push(g.slot); } return [...groups.values()]; }
function render() {
  $('#version').textContent = state.status?.version || '—'; $('#service-state').textContent = t(state.status?.paused ? 'paused' : 'running'); $('#fixture-warning').hidden = !state.status?.fixture; $('#capability-warning').hidden = Boolean(state.status?.capabilities.native_snapshot); $('#setup').hidden = Boolean(state.config.setup_complete);
  renderStores(); renderSelection(); renderJobs(); renderArchives(); updateFormatHelp();
}
let storesSignature = '';
function renderStores() {
  const signature = JSON.stringify([state.config.storage, document.documentElement.lang]); if (signature === storesSignature) return; storesSignature = signature;
  const list = $('#storage-list'), choices = $('#backup-stores'), filter = $('#archive-provider'); const old = filter.value; const prior = new Map($$('input', choices).map(c => [c.value, c.checked]));
  list.replaceChildren(); choices.replaceChildren(); filter.replaceChildren(new Option(t('allDestinations'), ''));
  for (const s of state.config.storage) {
    const row = text('div', '', 'row'), info = text('div', '', 'row-info'); info.append(icon('storage', 'row-icon'), text('strong', s.name || s.type), text('small', `${s.type.toUpperCase()} · ${s.tested ? t('tested') : t('notTested')}`));
    const actions = text('div', '', 'row-actions'); actions.append(button('testConnection', () => run('storage/test', { provider: s.id })), button('edit', () => openStorage(s)), button(s.enabled === false ? 'enable' : 'disable', async () => { await api('storage', { ...s, enabled: s.enabled === false }); await refresh(); })); row.append(info, actions); list.append(row);
    if (s.enabled !== false) { const c = choice(choices, s.id, s.name || s.type, 'providers', prior.get(s.id) ?? true); c.addEventListener('change', selectionSummary); } filter.add(new Option(s.name || s.type, s.id));
  }
  filter.value = old; if (!state.config.storage.some(s => s.enabled !== false)) empty(choices, 'noStorage'); if (!state.config.storage.length) empty(list, 'noStorage');
}
function renderSelection(force = false) {
  const signature = JSON.stringify([state.games, [...state.users], [...state.gameChoices], document.documentElement.lang]); if (!force && signature === state.selectionSignature) { selectionSummary(); return; } state.selectionSignature = signature;
  const users = [...new Set(state.games.map(g => g.user))], list = $('#users-list'); list.replaceChildren();
  for (const user of users) { const c = choice(list, user, userName(user), 'users', state.users.has(user)); c.parentElement.prepend(icon('user', 'avatar')); c.addEventListener('change', () => { if (c.checked) state.users.add(user); else state.users.delete(user); renderSelection(true); }); }
  if (!users.length) empty(list, 'noUsers'); $('#all-users').checked = users.length > 0 && users.every(u => state.users.has(u)); $('#all-users').indeterminate = state.users.size > 0 && !$('#all-users').checked;
  const groups = gameGroups().filter(g => state.users.has(g.user)); for (const g of groups) if (!state.gameChoices.has(g.key)) state.gameChoices.set(g.key, true);
  $('#game-selection').hidden = !groups.length; $('#all-games').checked = groups.length > 0 && groups.every(g => state.gameChoices.get(g.key)); $('#all-games').indeterminate = groups.some(g => state.gameChoices.get(g.key)) && !$('#all-games').checked;
  renderGameRows(groups); selectionSummary(); state.selectionSignature = JSON.stringify([state.games, [...state.users], [...state.gameChoices], document.documentElement.lang]);
}
function renderGameRows(groups = gameGroups().filter(g => state.users.has(g.user))) {
  const list = $('#games-list'), query = $('#game-search').value.toLocaleLowerCase(); list.replaceChildren(); if (!state.users.size) { empty(list, state.games.length ? 'selectUsersFirst' : 'noGames'); return; }
  for (const g of groups) {
    if (!`${gameName(g.title)} ${g.title} ${g.slots.join(' ')}`.toLocaleLowerCase().includes(query)) continue;
    const row = text('label', '', 'game-choice'); const c = document.createElement('input'); c.type = 'checkbox'; c.name = 'game_pairs'; c.value = g.key; c.checked = Boolean(state.gameChoices.get(g.key));
    const info = text('span', '', 'game-info'); info.append(text('strong', gameName(g.title)), text('small', `${g.title} · ${userName(g.user)}`), text('small', `${t('saveSlots')}: ${g.slots.length}`)); row.append(c, icon('game', 'game-cover'), info); list.append(row);
    c.addEventListener('change', () => { state.gameChoices.set(g.key, c.checked); const all = gameGroups().filter(x => state.users.has(x.user)); $('#all-games').checked = all.every(x => state.gameChoices.get(x.key)); $('#all-games').indeterminate = all.some(x => state.gameChoices.get(x.key)) && !$('#all-games').checked; selectionSummary(); state.selectionSignature = JSON.stringify([state.games, [...state.users], [...state.gameChoices], document.documentElement.lang]); });
  }
  if (!list.children.length) empty(list, 'noMatchingGames');
}
function selectedPairs() { return gameGroups().filter(g => state.users.has(g.user) && state.gameChoices.get(g.key)).map(g => ({ user: g.user, title: g.title })); }
function selectionSummary() { const pairs = selectedPairs(), users = new Set(pairs.map(g => g.user)), stores = $$('input[name=providers]:checked').length; $('#selection-summary').textContent = `${t('selectedUsers')}: ${users.size} · ${t('selectedGames')}: ${pairs.length} · ${t('destinations')}: ${stores}`; $('#backup-submit').disabled = !state.config?.setup_complete || !state.status?.capabilities.native_snapshot || !pairs.length || !stores; }
function renderJobs() {
  const list = $('#jobs-list'), signature = JSON.stringify([state.jobs, document.documentElement.lang]); if (list.dataset.signature === signature) return; list.dataset.signature = signature; list.replaceChildren();
  for (const j of state.jobs.slice(0, 12)) {
    const e = text('article', '', `job job-${j.state}`), heading = text('div', '', 'job-header'); heading.append(text('strong', t(`job_${j.kind}`)), text('span', t(`state_${j.state}`), 'job-state')); e.append(heading, text('p', new Date(j.created * 1000).toLocaleString(document.documentElement.lang)));
    if (j.total > 0) { const p = document.createElement('progress'); p.value = j.done; p.max = j.total; p.ariaLabel = t('progress'); e.append(p, text('p', `${j.done} / ${j.total}`)); }
    if (j.code) { const key = `error_${j.code}`; e.append(text('p', t(key) === key ? `${t('operationFailed')} (${j.code})` : t(key), 'job-error')); }
    if (j.result) { const d = document.createElement('details'); d.append(text('summary', t('details')), text('code', j.id), text('pre', JSON.stringify(j.result, null, 2))); e.append(d); }
    if (j.kind === 'updates_check' && j.result?.download_available) e.append(button('downloadUpdate', () => run('updates/download', { check_job: j.id })));
    if (['pending', 'running', 'retry_wait'].includes(j.state)) e.append(button('cancel', () => api('jobs/action', { id: j.id, action: 'cancel' }).then(refresh)));
    if (['failed', 'blocked', 'cancelled', 'partial'].includes(j.state)) e.append(button('retry', () => api('jobs/action', { id: j.id, action: 'retry' }).then(refresh))); list.append(e);
  }
  if (!state.jobs.length) empty(list, 'noOperations');
}
function archivePairs() {
  const versions = new Map(), provider = $('#archive-provider').value, query = $('#archive-search').value.toLocaleLowerCase();
  for (const b of state.backups) { const m = b.manifest || {}; if (provider && b.provider !== provider) continue; if (!`${gameName(m.title_id, m)} ${m.title_id} ${m.user_id} ${m.save_id}`.toLocaleLowerCase().includes(query)) continue; const key = `${b.id}/${b.provider}`; if (!versions.has(key)) versions.set(key, []); versions.get(key).push(b); } return [...versions.values()];
}
function renderArchives() {
  const signature = JSON.stringify([state.backups, state.config.storage, state.restoreTitle, $('#archive-provider').value, $('#archive-search').value, document.documentElement.lang]); if (signature === state.archiveSignature) return; state.archiveSignature = signature;
  const pairs = archivePairs(), list = $('#restore-games'); list.replaceChildren(); const games = new Map();
  for (const pair of pairs) { const m = pair[0].manifest || {}; if (!games.has(m.title_id)) games.set(m.title_id, { manifest: m, count: 0 }); games.get(m.title_id).count++; }
  for (const [title, g] of games) { const row = text('button', '', 'game-picker'); row.type = 'button'; const info = text('span', '', 'game-info'); info.append(text('strong', gameName(title, g.manifest)), text('small', title), text('small', `${t('availableVersions')}: ${g.count}`)); row.append(icon('game', 'game-cover'), info, icon('chevron')); row.addEventListener('click', () => { state.restoreTitle = title; state.archiveSignature = ''; renderArchives(); restoreStep('version'); }); list.append(row); }
  if (!games.size) empty(list, 'noArchives'); const versions = $('#archive-list'); versions.replaceChildren();
  for (const pair of pairs.filter(p => p[0].manifest?.title_id === state.restoreTitle)) {
    const b = pair[0], m = b.manifest || {}, row = text('article', '', 'row archive-row'), info = text('div', '', 'row-info'), store = state.config.storage.find(s => s.id === b.provider);
    info.append(text('strong', new Date(b.created * 1000).toLocaleString(document.documentElement.lang)), text('small', `${t('profile')} ${m.user_id} · ${m.save_id}`), text('small', `${store?.name || t('unknownStorage')} · ${pair.map(p => t(p.representation)).join(' + ')}`), text('small', t(pair.every(p => p.verified) ? 'verifiedBytes' : 'notVerified')));
    const actions = text('div', '', 'row-actions'); actions.append(button('chooseVersion', () => chooseVersion(pair), 'primary'), button('verify', () => run('verify', { id: b.id, provider: b.provider })), button(b.pinned ? 'unpin' : 'pin', () => run('pin', { id: b.id, provider: b.provider, pinned: !b.pinned }))); row.append(info, actions); versions.append(row);
  }
  $('#restore-game-heading').textContent = state.restoreTitle ? `${gameName(state.restoreTitle)} · ${state.restoreTitle}` : ''; if (!versions.children.length) empty(versions, 'noArchives');
}
function restoreStep(step) {
  state.restoreStep = step; for (const name of ['game', 'version', 'user', 'review']) $(`#restore-${name}-panel`).hidden = name !== step;
  for (const e of $$('[data-restore-step]')) { if (e.dataset.restoreStep === step) e.setAttribute('aria-current', 'step'); else e.removeAttribute('aria-current'); }
  $('#restore-back').hidden = step === 'game'; const heading = $(`#restore-${step}-panel h2`) || $('#restore h1'); heading.tabIndex = -1; heading.focus({ preventScroll: true });
}
function chooseVersion(pair) {
  state.restorePair = pair; state.targetUser = ''; $('#restore-form').reset(); $('#target-form').reset(); $('#target-user').required = true; $('#target-error').textContent = '';
  const select = $('#target-user'); select.replaceChildren(new Option(t('chooseUserPlaceholder'), '')); for (const user of [...new Set(state.games.map(g => g.user))]) select.add(new Option(userName(user), user));
  const source = pair[0].manifest.user_id; if ([...select.options].some(o => o.value === source)) select.value = source; restoreStep('user');
}
function reviewRestore() {
  const pair = state.restorePair, b = pair[0], m = b.manifest, dl = $('#restore-review'); dl.replaceChildren(); const store = state.config.storage.find(s => s.id === b.provider);
  for (const [label, value] of [['flowGame', `${gameName(m.title_id, m)} · ${m.title_id}`], ['flowVersion', new Date(b.created * 1000).toLocaleString(document.documentElement.lang)], ['sourceProfile', `${t('profile')} ${m.user_id}`], ['targetProfile', userName(state.targetUser)], ['storage', store?.name || t('unknownStorage')], ['saveSlot', m.save_id]]) dl.append(text('dt', t(label)), text('dd', value));
  const select = $('#restore-representation'); select.replaceChildren(); for (const p of pair) select.add(new Option(t(p.representation), p.representation)); $('#restore-representation-label').hidden = pair.length === 1;
  const rebind = state.targetUser !== m.user_id; $('#rebind-label').hidden = !rebind; $('#restore-form').elements.confirm_rebind.required = rebind;
  $('#restore-submit').disabled = !state.status?.capabilities.restore; $('#restore-unavailable').hidden = Boolean(state.status?.capabilities.restore); updateFormatHelp(); restoreStep('review');
}
function updateFormatHelp() {
  for (const select of $$('[data-format-help]')) { const help = $(`#${select.dataset.formatHelp}`); if (!help) continue; let value = select.value; if (value === 'inherit') value = state.config?.representation || 'both'; const key = `formatHelp_${value}`; help.textContent = t(key) === key ? '' : t(key); select.setAttribute('aria-describedby', help.id); }
  const select = $('#storage-form')?.elements.representation; if (select) { const value = select.value === 'inherit' ? state.config?.representation || 'both' : select.value; $('#storage-format-summary').textContent = `${t(value)}. ${t(`formatHelp_${value}`)}`; }
  const backup = $('#backup-form')?.elements.representation; if (backup) { const value = backup.value === 'inherit' ? state.config?.representation || 'both' : backup.value; $('#backup-format-summary').textContent = `${t(value)}. ${t(`formatHelp_${value}`)}`; }
}
async function refresh() {
  if (state.busy || !state.auth?.authenticated) return; state.busy = true;
  try { const [config, status, games, jobs, backups] = await Promise.all(['settings', 'status', 'games', 'jobs', 'backups'].map(p => api(p))); Object.assign(state, { config, status, games, jobs, backups }); render(); } catch (e) { notify(e.message, true); } finally { state.busy = false; }
}
async function run(path, data) { const result = await api(path, data); notify(`${t('jobQueued')} · ${result.id.slice(0, 12)}`); await refresh(); return result; }
function storageFields() {
  const type = $('#storage-type').value, root = $('#storage-fields'); root.replaceChildren();
  const fields = type === 'local' || type === 'usb' ? [['path', 'localPath']] : type === 'smb' ? [['host', 'host'], ['share', 'share'], ['folder', 'folder'], ['username', 'username'], ['password', 'password'], ['domain', 'domain']] : type === 'yandex' ? [['folder', 'folder'], ['token', 'oauthToken']] : [['url', 'endpoint'], ['username', 'username'], ['password', 'password']];
  for (const [name, label] of fields) {
    const l = text('label', ''); const input = document.createElement('input'); input.name = name; input.type = ['password', 'token'].includes(name) ? 'password' : 'text'; input.maxLength = name === 'token' ? 4096 : 1024; input.autocomplete = input.type === 'password' ? 'new-password' : 'off'; if (['path', 'host', 'share', 'url'].includes(name)) input.required = true;
    if (name === 'path') input.value = type === 'local' ? '/data/ps5-save-backup/backups' : '/mnt/usb0/PS5SaveBackup'; if (name === 'folder' && type === 'yandex') input.value = 'PS5SaveBackup'; l.append(text('span', t(label)), input); root.append(l);
    if (input.type === 'password' && editingStorage?.type === type && editingStorage[`has_${name}`]) { const clear = document.createElement('input'); clear.type = 'checkbox'; clear.dataset.clearSecret = name; const clearLabel = text('label', '', 'check'); clearLabel.append(clear, text('span', t('clearSavedSecret'))); root.append(text('p', t('keepSavedSecret'), 'muted'), clearLabel); }
  }
  if (type === 'smb') { const l = text('label', '', 'check'), c = document.createElement('input'); c.type = 'checkbox'; c.name = 'encryption'; l.append(c, text('span', t('requireSMBEncryption'))); root.append(l, text('p', t('signingRequired'), 'muted')); }
  $('#storage-warning').hidden = !['ftp', 'usb'].includes(type); $('#storage-warning').textContent = t(type === 'ftp' ? 'ftpWarning' : 'usbWarning');
}
function formObject(form) { const result = Object.fromEntries(new FormData(form)); for (const input of form.elements) { if (!input.name) continue; if (input.type === 'checkbox') result[input.name] = input.checked; else if (input.type === 'number') result[input.name] = Number(input.value); } return result; }
let editingStorage = null;
function openStorage(existing = null) {
  if (existing instanceof Event) existing = null; editingStorage = existing; $('#storage-form').reset(); $('#storage-dialog-heading').textContent = t(existing ? 'editStorage' : 'addStorage'); if (existing) $('#storage-type').value = existing.type; storageFields();
  if (existing) for (const e of $('#storage-form').elements) if (e.name && !['password', 'token', 'archive_password'].includes(e.name) && existing[e.name] !== undefined) { if (e.type === 'checkbox') e.checked = existing[e.name]; else e.value = existing[e.name]; }
  $('#clear-archive-password-label').hidden = !existing?.has_archive_password; updateFormatHelp(); $('#storage-dialog').showModal();
}
async function finishLogin() {
  await refresh(); if (!state.config) return;
  if (!localStorage.getItem('preferences_initialized')) { await language(localStorage.getItem('language') || state.config.language || 'auto'); theme(localStorage.getItem('theme') || state.config.theme || 'dark'); style(localStorage.getItem('ui_style') || state.config.ui_style || 'gaming'); localStorage.setItem('preferences_initialized', '1'); }
  fillSettings();
}
async function boot() {
  const saved = { language: localStorage.getItem('language'), theme: localStorage.getItem('theme'), ui_style: localStorage.getItem('ui_style') };
  theme(saved.theme || 'dark'); style(saved.ui_style || 'gaming'); await language(saved.language || 'auto'); for (const [key, value] of Object.entries(saved)) if (!value) localStorage.removeItem(key);
  state.auth = await api('auth'); if (state.auth.authenticated) { state.csrf = state.auth.csrf || ''; if (!state.csrf) state.csrf = (await api('auth/login', {})).csrf; await finishLogin(); } else { $('#login-help').textContent = t(state.auth.pairing_required ? 'pairingHelp' : 'passwordHelp'); $('#login-label').textContent = t(state.auth.pairing_required ? 'pairingKey' : 'password'); $('#login-dialog').showModal(); }
}
$$('[data-tab]').forEach(e => e.addEventListener('click', () => { tab(e.dataset.tab); if (e.dataset.tab === 'settings' && state.config) fillSettings(); }));
$$('[data-close]').forEach(e => e.addEventListener('click', () => $(`#${e.dataset.close}`).close()));
$('#login-dialog').addEventListener('cancel', e => e.preventDefault());
for (const e of $$('[data-language-choice]')) e.addEventListener('click', () => { $('#language-menu').open = false; preference('language', e.dataset.languageChoice).catch(e => notify(e.message, true)); });
for (const e of $$('[data-theme-choice]')) e.addEventListener('click', () => { $('#theme-menu').open = false; preference('theme', e.dataset.themeChoice).catch(e => notify(e.message, true)); });
for (const [id, key] of [['settings-language', 'language'], ['settings-theme', 'theme'], ['settings-style', 'ui_style']]) $(`#${id}`).addEventListener('change', e => preference(key, e.target.value).catch(e => notify(e.message, true)));
for (const e of $$('.appearance-menu')) e.addEventListener('toggle', () => { if (e.open) for (const other of $$('.appearance-menu')) if (other !== e) other.open = false; });
document.addEventListener('keydown', e => { if (e.key === 'Escape') for (const menu of $$('.appearance-menu')) menu.open = false; });
document.addEventListener('click', e => { for (const menu of $$('.appearance-menu')) if (!menu.contains(e.target)) menu.open = false; });
$('#login-form').addEventListener('submit', async e => { e.preventDefault(); try { const secret = $('#login-secret').value; const result = await api('auth/login', state.auth.pairing_required ? { pairing_key: secret } : { password: secret }); $('#login-secret').value = ''; state.csrf = result.csrf; state.auth.authenticated = true; $('#login-dialog').close(); await finishLogin(); } catch (error) { $('#login-error').textContent = error.message; } });
$('#setup-auth').addEventListener('change', e => { $('#setup-password-label').hidden = e.target.value === 'none'; $('#setup-form').elements.password.required = e.target.value === 'password'; });
$('#setup-form').addEventListener('submit', async e => { e.preventDefault(); try { await api('setup', formObject(e.target)); e.target.elements.password.value = ''; notify(t('setupComplete')); await refresh(); } catch (error) { notify(error.message, true); } });
$('#all-users').addEventListener('change', e => { state.users = new Set(e.target.checked ? state.games.map(g => g.user) : []); renderSelection(true); });
$('#all-games').addEventListener('change', e => { for (const g of gameGroups().filter(g => state.users.has(g.user))) state.gameChoices.set(g.key, e.target.checked); renderSelection(true); });
$('#game-search').addEventListener('input', () => renderGameRows());
$('#storage-type').addEventListener('change', storageFields); $('#add-storage').addEventListener('click', openStorage); $('#setup-add').addEventListener('click', openStorage);
$('#storage-form').addEventListener('submit', async e => {
  e.preventDefault(); try { const data = formObject(e.target); data.enabled = editingStorage?.enabled ?? true; if (editingStorage) data.id = editingStorage.id;
    for (const key of ['password', 'token', 'archive_password']) if (!data[key]) delete data[key]; for (const input of $$('[data-clear-secret]:checked', e.target)) data[input.dataset.clearSecret] = ''; if ($('#clear-archive-password').checked) data.archive_password = '';
    await api('storage', data); editingStorage = null; e.target.reset(); $('#storage-dialog').close(); await refresh(); tab('settings'); notify(t('connectionSaved'));
  } catch (error) { notify(error.message, true); }
});
$$('[data-format-help]').forEach(e => e.addEventListener('change', updateFormatHelp));
$('#settings-form').addEventListener('submit', async e => { e.preventDefault(); try { await api('settings', formObject(e.target), 'PUT'); notify(t('settingsSaved')); await refresh(); } catch (error) { notify(error.message, true); } });
$('#backup-form').addEventListener('submit', async e => {
  e.preventDefault(); try { const data = { mode: e.target.elements.mode.value, users: [...state.users], selections: selectedPairs(), providers: $$('input[name=providers]:checked', e.target).map(c => c.value) };
    if (!data.users.length) throw new Error(t('chooseUser')); if (!data.selections.length) throw new Error(t('chooseGame')); if (!data.providers.length) throw new Error(t('chooseDestination')); if (e.target.elements.representation.value !== 'inherit') data.representation = e.target.elements.representation.value; await run('backup', data);
  } catch (error) { notify(error.message, true); }
});
$('#restore-back').addEventListener('click', () => restoreStep({ version: 'game', user: 'version', review: 'user' }[state.restoreStep] || 'game'));
$('#target-form').addEventListener('submit', e => { e.preventDefault(); state.targetUser = $('#manual-target-user').value.trim() || $('#target-user').value; if (!/^[a-zA-Z0-9_-]{1,64}$/.test(state.targetUser)) { $('#target-error').textContent = t('chooseUser'); return; } $('#restore-form').reset(); reviewRestore(); });
$('#manual-target-user').addEventListener('input', e => { $('#target-user').required = !e.target.value.trim(); });
$('#restore-form').addEventListener('submit', async e => { e.preventDefault(); try { if (!state.status?.capabilities.restore) throw new Error(t('restoreUnavailable')); const data = formObject(e.target), b = state.restorePair.find(b => b.representation === data.representation); if (!b || !data.confirm) throw new Error(t('confirmTarget')); await run('restore', { ...data, target_user: state.targetUser, id: b.id, provider: b.provider }); restoreStep('game'); tab('backup'); } catch (error) { notify(error.message, true); } });
$('#archive-search').addEventListener('input', renderArchives); $('#archive-provider').addEventListener('change', renderArchives);
$('#reindex').addEventListener('click', () => run('reindex', {}).catch(e => notify(e.message, true)));
$('#verify-all').addEventListener('click', () => run('verify', {}).catch(e => notify(e.message, true)));
$('#open-setup').addEventListener('click', () => { tab('backup'); $('#setup').hidden = false; $('#setup-heading').focus(); });
function downloadSettings(value, filename) { const url = URL.createObjectURL(new Blob([JSON.stringify(value, null, 2)], { type: 'application/json' })); const a = document.createElement('a'); a.href = url; a.download = filename; a.click(); URL.revokeObjectURL(url); }
$('#export').addEventListener('click', async () => { try { downloadSettings(await api('export'), 'ps5-save-backup-settings.json'); } catch (e) { notify(e.message, true); } });
$('#check-updates').addEventListener('click', () => run('updates/check', {}).catch(e => notify(e.message, true)));
$('#logout').addEventListener('click', async () => { await api('auth/logout', {}); location.reload(); });
let transferMode = '', importToken = '';
function openTransfer(mode) {
  transferMode = mode; importToken = ''; $('#transfer-form').reset(); $('#transfer-error').textContent = ''; $('#transfer-file-label').hidden = mode !== 'import'; $('#transfer-form').elements.file.required = mode === 'import'; $('#transfer-form').elements.password.required = mode === 'export';
  $('#transfer-heading').textContent = t(mode === 'export' ? 'protectedExport' : 'importSettings'); $('#transfer-submit').textContent = t(mode === 'export' ? 'downloadProtected' : 'previewImport'); $('#transfer-submit').hidden = false; $('#transfer-confirm').hidden = true; $('#transfer-preview').hidden = true; $('#transfer-dialog').showModal();
}
$('#export').after(button('protectedExport', () => openTransfer('export')), button('importSettings', () => openTransfer('import')));
$('#transfer-dialog').addEventListener('close', () => { $('#transfer-form').reset(); importToken = ''; });
$('#transfer-form').addEventListener('submit', async e => {
  e.preventDefault(); const form = e.target; $('#transfer-error').textContent = ''; $('#transfer-submit').disabled = true;
  try {
    if (transferMode === 'export') { const value = await api('export/protected', { password: form.elements.password.value }); form.elements.password.value = ''; downloadSettings(value, 'ps5-save-backup-settings.encrypted.json'); $('#transfer-dialog').close(); }
    else {
      const file = form.elements.file.files[0]; if (!file || file.size > 1024 * 1024) throw new Error(t('settingsFileLimit')); const value = JSON.parse(await file.text());
      const preview = await api('import/preview', value.format === 'PS5SBK01' ? { protected: value, password: form.elements.password.value } : { config: value }); form.elements.password.value = ''; importToken = preview.token;
      const box = $('#transfer-preview'); box.replaceChildren(text('p', t('importConsequences'), 'warning'), text('p', `${t('connectionsToImport')}: ${preview.settings.storage.length}`), text('p', t(preview.includes_secrets ? 'secretsIncluded' : 'secretsExcluded')));
      for (const connection of preview.settings.storage) box.append(text('p', `${connection.name} · ${connection.type.toUpperCase()}`)); box.hidden = false; $('#transfer-confirm').hidden = false; $('#transfer-submit').hidden = true;
    }
  } catch (error) { form.elements.password.value = ''; $('#transfer-error').textContent = error.message; }
  finally { $('#transfer-submit').disabled = false; }
});
$('#transfer-confirm').addEventListener('click', async () => { try { await api('import/confirm', { token: importToken, confirm: true }); $('#transfer-dialog').close(); await refresh(); fillSettings(); tab('backup'); notify(t('importComplete')); } catch (e) { $('#transfer-error').textContent = e.message; } });
boot().catch(e => notify(`${t('connectionFailed')}: ${e.message}`, true)); setInterval(refresh, 2500);
