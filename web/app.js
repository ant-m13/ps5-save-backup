'use strict';
const $ = (s, p = document) => p.querySelector(s);
const $$ = (s, p = document) => [...p.querySelectorAll(s)];
const state = { dict: {}, config: null, status: null, games: [], jobs: [], backups: [], csrf: '', auth: null, restore: null, busy: false };
const t = (key) => state.dict[key] || key;
function text(tag, content, cls) { const e = document.createElement(tag); e.textContent = content; if (cls) e.className = cls; return e; }
function translate() { $$('[data-i18n]').forEach(e => { e.textContent = t(e.dataset.i18n); }); $('#navigation').ariaLabel = t('navigation'); }
async function language(value) { const lang = value === 'auto' ? (navigator.language.startsWith('ru') ? 'ru' : 'en') : value; state.dict = await (await fetch(`/i18n/${lang}.json`)).json(); document.documentElement.lang = lang; localStorage.setItem('language', value); translate(); if (state.config) render(); }
function theme(value) { if (value === 'system') delete document.documentElement.dataset.theme; else document.documentElement.dataset.theme = value; localStorage.setItem('theme', value); }
function notify(message, error = false) { const n = $('#notice'); n.textContent = message; n.hidden = false; n.setAttribute('role', error ? 'alert' : 'status'); }
async function api(path, data, method) {
  const options = { method: method || (data === undefined ? 'GET' : 'POST'), headers: {} };
  if (data !== undefined) { options.body = JSON.stringify(data); options.headers['Content-Type'] = 'application/json'; options.headers['X-CSRF-Token'] = state.csrf; }
  const response = await fetch(`/api/v1/${path}`, options); const result = await response.json();
  if (!response.ok) { const error = new Error(t(`error_${result.error}`) === `error_${result.error}` ? `${t('operationFailed')} (${result.error})` : t(`error_${result.error}`)); error.code = result.error; throw error; }
  return result;
}
function tab(name) { $$('.section').forEach(e => { e.hidden = e.id !== name; }); $$('[data-tab]').forEach(e => { const active = e.dataset.tab === name; e.classList.toggle('active', active); if (active) e.setAttribute('aria-current', 'page'); else e.removeAttribute('aria-current'); }); }
function empty(parent, key) { parent.replaceChildren(text('p', t(key), 'empty')); }
function button(label, handler, cls = 'secondary') { const b = text('button', t(label), cls); b.type = 'button'; b.addEventListener('click', () => Promise.resolve().then(handler).catch(e => notify(e.message, true))); return b; }
function choice(parent, value, label, name, checked = true) { const l = text('label', '', 'choice'); const c = document.createElement('input'); c.type = 'checkbox'; c.name = name; c.value = value; c.checked = checked; l.append(c, text('span', label)); parent.append(l); }
function fillSettings() { const f = $('#settings-form'); for (const e of f.elements) if (e.name && state.config[e.name] !== undefined) { if (e.type === 'checkbox') e.checked = state.config[e.name]; else e.value = state.config[e.name]; } }
function render() {
  $('#version').textContent = state.status?.version || '—'; $('#service-state').textContent = t(state.status?.paused ? 'paused' : 'running');
  $('#fixture-warning').hidden = !state.status?.fixture; $('#capability-warning').hidden = Boolean(state.status?.capabilities.native_snapshot);
  $('#setup').hidden = Boolean(state.config.setup_complete); $('#backup-submit').disabled = !state.config.setup_complete || !state.status?.capabilities.native_snapshot;
  renderStores(); renderGames(); renderJobs(); renderArchives();
}
function renderStores() {
  const list = $('#storage-list'), choices = $('#backup-stores'), filter = $('#archive-provider'); const old = filter.value;
  const prior = new Map($$('input', choices).map(c => [c.value, c.checked]));
  list.replaceChildren(); choices.replaceChildren(); filter.replaceChildren(new Option(t('allDestinations'), ''));
  for (const s of state.config.storage) {
    const row = text('div', '', 'row'), info = text('div', ''); info.append(text('strong', s.name || s.type), text('small', `${s.type.toUpperCase()} · ${s.tested ? t('tested') : t('notTested')}`));
    const actions = text('div', '', 'row-actions'); actions.append(button('testConnection', () => run('storage/test', { provider: s.id }))); row.append(info, actions); list.append(row);
    if (s.enabled !== false) choice(choices, s.id, s.name || s.type, 'providers', prior.get(s.id) ?? true); filter.add(new Option(s.name || s.type, s.id));
  }
  filter.value = old;
  if (!state.config.storage.length) { empty(list, 'noStorage'); empty(choices, 'noStorage'); }
}
function renderGames() {
  const list = $('#games-list'); const prior = new Map($$('input', list).map(c => [c.value, c.checked])); list.replaceChildren();
  for (const g of state.games) choice(list, g.title, `${g.title} / ${g.slot} · ${t('profile')} ${g.user}`, 'titles', prior.get(g.title) ?? true);
  if (!state.games.length) empty(list, 'noGames');
}
function renderJobs() {
  const list = $('#jobs-list'); list.replaceChildren();
  for (const j of state.jobs.slice(0, 12)) {
    const e = text('article', '', 'job'), heading = text('div', '', 'job-header'); heading.append(text('strong', t(`job_${j.kind}`)), text('span', t(`state_${j.state}`)));
    e.append(heading, text('code', j.id.slice(0, 12)), text('p', new Date(j.created * 1000).toLocaleString(document.documentElement.lang)));
    if (j.result) { const d = document.createElement('details'); d.append(text('summary', t('details')), text('pre', JSON.stringify(j.result, null, 2))); e.append(d); }
    if (j.kind === 'updates_check' && j.result?.download_available) e.append(button('downloadUpdate', () => run('updates/download', { check_job: j.id })));
    if (j.total > 0) { const p = document.createElement('progress'); p.value = j.done; p.max = j.total; p.ariaLabel = t('progress'); e.append(p, text('p', `${j.done} / ${j.total}`)); }
    if (j.code) e.append(text('p', t(`error_${j.code}`) === `error_${j.code}` ? `${t('operationFailed')} (${j.code})` : t(`error_${j.code}`)));
    if (['pending', 'running', 'retry_wait'].includes(j.state)) e.append(button('cancel', () => api('jobs/action', { id: j.id, action: 'cancel' }).then(refresh)));
    if (['failed', 'blocked', 'cancelled', 'partial'].includes(j.state)) e.append(button('retry', () => api('jobs/action', { id: j.id, action: 'retry' }).then(refresh)));
    list.append(e);
  }
  if (!state.jobs.length) empty(list, 'noOperations');
}
function renderArchives() {
  const list = $('#archive-list'), query = $('#archive-search').value.toLowerCase(), provider = $('#archive-provider').value; list.replaceChildren();
  const versions = new Map();
  for (const b of state.backups) { const m = b.manifest || {}; if (provider && b.provider !== provider) continue; if (!`${m.title_id} ${m.user_id} ${m.save_id}`.toLowerCase().includes(query)) continue; const key = `${b.id}/${b.provider}`; if (!versions.has(key)) versions.set(key, []); versions.get(key).push(b); }
  for (const pair of versions.values()) {
    const b = pair[0], m = b.manifest || {}, row = text('article', '', 'row'), info = text('div', '');
    info.append(text('strong', `${m.title_id} / ${m.save_id}`), text('small', `${new Date(b.created * 1000).toLocaleString(document.documentElement.lang)} · ${t('profile')} ${m.user_id}`), text('small', `${pair.map(p => t(p.representation)).join(' + ')} · ${t(b.verified ? 'verifiedBytes' : 'notVerified')}`));
    const actions = text('div', '', 'row-actions'); actions.append(button('verify', () => run('verify', { id: b.id, provider: b.provider })), button(b.pinned ? 'unpin' : 'pin', () => run('pin', { id: b.id, provider: b.provider, pinned: !b.pinned })));
    const restore = button('restore', () => { state.restore = b; $('#restore-description').textContent = `${m.title_id} / ${m.save_id} · ${b.id}`; $('#restore-form').elements.target_user.value = m.user_id; $('#restore-dialog').showModal(); }); restore.disabled = !state.status?.capabilities.restore; actions.append(restore); row.append(info, actions); list.append(row);
  }
  if (!versions.size) empty(list, 'noArchives');
}
async function refresh() {
  if (state.busy || !state.auth?.authenticated) return;
  state.busy = true;
  try { const [config, status, games, jobs, backups] = await Promise.all(['settings', 'status', 'games', 'jobs', 'backups'].map(p => api(p))); state.config = config; state.status = status; state.games = games; state.jobs = jobs; state.backups = backups; render(); }
  catch (e) { notify(e.message, true); } finally { state.busy = false; }
}
async function run(path, data) { const result = await api(path, data); notify(`${t('jobQueued')} · ${result.id}`); await refresh(); return result; }
function storageFields() {
  const type = $('#storage-type').value, root = $('#storage-fields'); root.replaceChildren();
  const fields = type === 'local' || type === 'usb' ? [['path', 'localPath']] : type === 'smb' ? [['host', 'host'], ['share', 'share'], ['folder', 'folder'], ['username', 'username'], ['password', 'password'], ['domain', 'domain']] : type === 'yandex' ? [['folder', 'folder'], ['token', 'oauthToken']] : [['url', 'endpoint'], ['username', 'username'], ['password', 'password']];
  for (const [name, label] of fields) { const l = text('label', ''); const input = document.createElement('input'); input.name = name; input.type = ['password', 'token'].includes(name) ? 'password' : 'text'; input.maxLength = name === 'token' ? 4096 : 1024; input.autocomplete = input.type === 'password' ? 'new-password' : 'off'; if (['path', 'host', 'share', 'url'].includes(name)) input.required = true; if (name === 'path') input.value = type === 'local' ? '/data/ps5-save-backup/backups' : '/mnt/usb0/PS5SaveBackup'; if (name === 'folder' && type === 'yandex') input.value = 'PS5SaveBackup'; l.append(text('span', t(label)), input); root.append(l); }
  if (type === 'smb') { const l = text('label', '', 'check'), c = document.createElement('input'); c.type = 'checkbox'; c.name = 'encryption'; l.append(c, text('span', t('requireSMBEncryption'))); root.append(l, text('p', t('signingRequired'), 'muted')); }
  $('#storage-warning').hidden = !['ftp', 'usb'].includes(type); $('#storage-warning').textContent = t(type === 'ftp' ? 'ftpWarning' : 'usbWarning');
}
function formObject(form) { const result = Object.fromEntries(new FormData(form)); for (const input of form.elements) { if (!input.name) continue; if (input.type === 'checkbox') result[input.name] = input.checked; else if (input.type === 'number') result[input.name] = Number(input.value); } return result; }
function openStorage() { $('#storage-form').reset(); storageFields(); $('#storage-dialog').showModal(); }
async function boot() {
  const lang = localStorage.getItem('language') || 'auto', appearance = localStorage.getItem('theme') || 'system'; $('#language').value = lang; $('#theme').value = appearance; theme(appearance); await language(lang);
  state.auth = await api('auth');
  if (state.auth.authenticated) { state.csrf = state.auth.csrf || ''; if (!state.csrf) { const login = await api('auth/login', {}); state.csrf = login.csrf; } await refresh(); fillSettings(); }
  else { $('#login-help').textContent = t(state.auth.pairing_required ? 'pairingHelp' : 'passwordHelp'); $('#login-label').textContent = t(state.auth.pairing_required ? 'pairingKey' : 'password'); $('#login-dialog').showModal(); }
}
$$('[data-tab]').forEach(e => e.addEventListener('click', () => { tab(e.dataset.tab); if (e.dataset.tab === 'settings' && state.config) fillSettings(); }));
$$('[data-close]').forEach(e => e.addEventListener('click', () => $(`#${e.dataset.close}`).close()));
$('#login-dialog').addEventListener('cancel', e => e.preventDefault());
$('#language').addEventListener('change', async e => { await language(e.target.value); if (state.config) await api('settings', { language: e.target.value }, 'PUT').catch(e => notify(e.message, true)); });
$('#theme').addEventListener('change', e => { theme(e.target.value); if (state.config) api('settings', { theme: e.target.value }, 'PUT').catch(e => notify(e.message, true)); });
$('#login-form').addEventListener('submit', async e => { e.preventDefault(); try { const secret = $('#login-secret').value; const result = await api('auth/login', state.auth.pairing_required ? { pairing_key: secret } : { password: secret }); $('#login-secret').value = ''; state.csrf = result.csrf; state.auth.authenticated = true; $('#login-dialog').close(); await refresh(); fillSettings(); } catch (error) { $('#login-error').textContent = error.message; } });
$('#setup-auth').addEventListener('change', e => { $('#setup-password-label').hidden = e.target.value === 'none'; $('#setup-form').elements.password.required = e.target.value === 'password'; });
$('#setup-form').addEventListener('submit', async e => { e.preventDefault(); try { await api('setup', formObject(e.target)); e.target.elements.password.value = ''; notify(t('setupComplete')); await refresh(); } catch (error) { notify(error.message, true); } });
$('#storage-type').addEventListener('change', storageFields); $('#add-storage').addEventListener('click', openStorage); $('#setup-add').addEventListener('click', openStorage);
$('#storage-form').addEventListener('submit', async e => { e.preventDefault(); try { const data = formObject(e.target); data.enabled = true; if (!data.archive_password) delete data.archive_password; await api('storage', data); e.target.reset(); $('#storage-dialog').close(); await refresh(); tab('settings'); notify(t('connectionSaved')); } catch (error) { notify(error.message, true); } });
$('#settings-form').addEventListener('submit', async e => { e.preventDefault(); try { await api('settings', formObject(e.target), 'PUT'); notify(t('settingsSaved')); await refresh(); } catch (error) { notify(error.message, true); } });
$('#backup-form').addEventListener('submit', async e => { e.preventDefault(); try { const data = formObject(e.target); data.providers = $$('input[name=providers]:checked', e.target).map(c => c.value); if (!data.providers.length) throw new Error(t('chooseDestination')); if (data.mode === 'selected') { data.titles = [...new Set($$('input[name=titles]:checked', e.target).map(c => c.value))]; if (!data.titles.length) throw new Error(t('chooseGame')); } else delete data.titles; if (data.representation === 'inherit') delete data.representation; await run('backup', data); } catch (error) { notify(error.message, true); } });
$('#restore-form').addEventListener('submit', async e => { e.preventDefault(); try { const b = state.restore; await run('restore', { ...formObject(e.target), confirm: true, id: b.id, provider: b.provider, representation: b.representation }); $('#restore-dialog').close(); tab('backup'); } catch (error) { notify(error.message, true); } });
$('#archive-search').addEventListener('input', renderArchives); $('#archive-provider').addEventListener('change', renderArchives);
$('#reindex').addEventListener('click', () => run('reindex', {}).catch(e => notify(e.message, true)));
$('#verify-all').addEventListener('click', () => run('verify', {}).catch(e => notify(e.message, true)));
$('#open-setup').addEventListener('click', () => { tab('backup'); $('#setup').hidden = false; $('#setup-heading').focus(); });
$('#export').addEventListener('click', async () => { try { const config = await api('export'); const url = URL.createObjectURL(new Blob([JSON.stringify(config, null, 2)], { type: 'application/json' })); const a = document.createElement('a'); a.href = url; a.download = 'ps5-save-backup-settings.json'; a.click(); URL.revokeObjectURL(url); } catch (e) { notify(e.message, true); } });
$('#check-updates').addEventListener('click', () => run('updates/check', {}).catch(e => notify(e.message, true)));
$('#logout').addEventListener('click', async () => { await api('auth/logout', {}); location.reload(); });
boot().catch(e => notify(`${t('connectionFailed')}: ${e.message}`, true)); setInterval(refresh, 2500);
