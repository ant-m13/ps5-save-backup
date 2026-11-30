const { test, expect } = require('@playwright/test');

async function ready(page) {
  await page.goto('/');
  await expect(page.locator('#users-list input')).toHaveCount(2);
}

test('three icon sections, selected backup, verification and settings use the real API', async ({ page }) => {
  const errors = []; page.on('pageerror', e => errors.push(e.message));
  await ready(page);
  await expect(page.locator('nav button')).toHaveCount(3);
  await expect(page.locator('nav svg use')).toHaveCount(3);
  expect(await page.locator('nav').innerText()).not.toMatch(/01|02|03/);
  await expect(page.locator('#backup-submit')).toBeDisabled();
  await page.locator('#all-users').check();
  await expect(page.locator('#backup-submit')).toBeEnabled();
  await page.locator('#backup-submit').click();
  await expect(page.locator('#notice')).toContainText(/queued|очереди/i);
  await page.locator('[data-tab=restore]').click();
  await page.locator('#restore-games button').first().click();
  await expect(page.locator('#archive-list article').first()).toBeVisible();
  await page.locator('#archive-list article').first().getByRole('button', { name: /verify|проверить/i }).click();
  await page.locator('[data-tab=settings]').click();
  await expect(page.locator('#storage-list .row')).toHaveCount(1);
  await page.locator('#settings-form [name=device_name]').fill('Synthetic console');
  await page.locator('#settings-form button[type=submit]').click();
  await expect(page.locator('#notice')).toContainText(/saved|сохранены/i);
  expect(errors).toEqual([]);
});

test('users are selected before games; identical titles stay bound to their own user', async ({ page }) => {
  await ready(page);
  await expect(page.locator('#games-list input')).toHaveCount(0);
  await page.locator('#users-list input[value=profile_01]').check();
  await expect(page.locator('#games-list input')).toHaveCount(1);
  await page.locator('#users-list input[value=profile_02]').check();
  await expect(page.locator('#games-list input')).toHaveCount(3);
  const secondCopy = page.locator('#games-list label').filter({ hasText: /PPSA12345.*profile_02/ }).locator('input');
  await secondCopy.uncheck();
  await expect(page.locator('#all-games')).not.toBeChecked();
  await secondCopy.focus();
  await page.waitForResponse(r => r.url().endsWith('/api/v1/jobs') && r.request().method() === 'GET');
  await expect(secondCopy).not.toBeChecked(); await expect(secondCopy).toBeFocused();
  const pending = page.waitForRequest(r => r.url().endsWith('/api/v1/backup') && r.method() === 'POST');
  await page.locator('#backup-submit').click();
  const payload = (await pending).postDataJSON();
  expect(payload.selections).toEqual(expect.arrayContaining([{ user: 'profile_01', title: 'PPSA12345' }, { user: 'profile_02', title: 'PPSA67890' }]));
  expect(payload.selections).toHaveLength(2);
  expect(payload.selections).not.toContainEqual({ user: 'profile_02', title: 'PPSA12345' });
  await page.locator('#all-users').uncheck(); await expect(page.locator('#backup-submit')).toBeDisabled();
});

test('compact header controls and settings stay synchronized; both visual styles persist', async ({ page }) => {
  await ready(page);
  await expect(page.locator('.top select')).toHaveCount(0);
  await page.locator('#language-trigger').click(); await page.locator('[data-language-choice=ru]').click();
  await expect(page.locator('html')).toHaveAttribute('lang', 'ru'); await expect(page.locator('#language-short')).toHaveText('RU');
  await page.locator('#theme-trigger').click(); await page.locator('[data-theme-choice=dark]').click();
  await page.locator('[data-tab=settings]').click();
  await expect(page.locator('#settings-language')).toHaveValue('ru'); await expect(page.locator('#settings-theme')).toHaveValue('dark');
  await page.locator('#settings-style').selectOption('simple'); await expect(page.locator('html')).toHaveAttribute('data-style', 'simple');
  await page.reload(); await expect(page.locator('#users-list input')).toHaveCount(2); await expect(page.locator('html')).toHaveAttribute('data-style', 'simple');
  await page.locator('[data-tab=settings]').click(); await page.locator('#settings-style').selectOption('gaming');
  await expect(page.locator('html')).toHaveAttribute('data-style', 'gaming');
});

test('storage dialog explains formats and password protection separately', async ({ page }) => {
  await ready(page); await page.locator('[data-tab=settings]').click(); await page.locator('#add-storage').click();
  await expect(page.locator('#storage-dialog')).toBeVisible();
  await expect(page.locator('#storage-format-summary')).toContainText(/container|контейнер/i);
  await page.locator('#storage-type').selectOption('smb');
  await expect(page.locator('#storage-fields [name=share]')).toBeVisible();
  await expect(page.locator('#storage-fields [name=encryption]')).toBeVisible();
  await page.locator('#storage-form details summary').click();
  await page.locator('#storage-form [name=representation]').selectOption('decrypted');
  await expect(page.locator('#storage-format-help')).toContainText(/registration|зарегистрировать/i);
  await page.locator('#storage-type').selectOption('yandex');
  await expect(page.locator('#storage-fields [name=token]')).toHaveAttribute('type', 'password');
  await page.keyboard.press('Escape'); await expect(page.locator('#storage-dialog')).not.toBeVisible();
  await page.keyboard.press('Tab'); expect(await page.evaluate(() => document.activeElement !== document.body)).toBeTruthy();
});

test('restore walks through game, version, user and explicit review without writing', async ({ page }) => {
  const restores = []; page.on('request', r => { if (r.url().endsWith('/api/v1/restore') && r.method() === 'POST') restores.push(r); });
  await ready(page); await page.locator('[data-tab=restore]').click();
  await page.locator('#restore-games button').filter({ hasText: 'PPSA12345' }).click();
  await expect(page.locator('[data-restore-step=version]')).toHaveAttribute('aria-current', 'step');
  await page.locator('#archive-list button.primary').first().click();
  await expect(page.locator('#restore-user-panel')).toBeVisible();
  await page.locator('#target-user').selectOption('profile_02');
  await page.locator('#target-form button[type=submit]').click();
  await expect(page.locator('#restore-review-panel')).toBeVisible();
  await expect(page.locator('#restore-review')).toContainText('profile_02');
  await expect(page.locator('#restore-form input[name=confirm]')).not.toBeChecked();
  await page.locator('#restore-back').click(); await expect(page.locator('#restore-user-panel')).toBeVisible();
  expect(restores).toHaveLength(0);
});

test('synthetic restore requires both confirmations and completes through the real worker', async ({ page }) => {
  const requests = []; page.on('request', r => { if (r.url().endsWith('/api/v1/restore') && r.method() === 'POST') requests.push(r.postDataJSON()); });
  await ready(page); await page.locator('[data-tab=restore]').click();
  await page.locator('#restore-games button').filter({ hasText: 'PPSA12345' }).click();
  await page.locator('#archive-list article').filter({ hasText: 'profile_01' }).first().locator('button.primary').click();
  await page.locator('#target-user').selectOption('profile_02');
  await page.locator('#target-form button[type=submit]').click();
  await expect(page.locator('#restore-review-panel')).toBeVisible();
  await page.locator('#restore-submit').click(); expect(requests).toHaveLength(0);
  await page.locator('#restore-form input[name=confirm]').check();
  await page.locator('#restore-submit').click(); expect(requests).toHaveLength(0);
  await page.locator('#restore-form input[name=confirm_rebind]').check();
  const pending = page.waitForResponse(r => r.url().endsWith('/api/v1/restore') && r.request().method() === 'POST');
  await page.locator('#restore-submit').click(); const response = await pending; expect(response.status()).toBe(202);
  const job = await response.json();
  expect(requests).toHaveLength(1); expect(requests[0]).toMatchObject({ target_user: 'profile_02', confirm: true, confirm_rebind: true });
  await expect.poll(async () => (await (await page.request.get('/api/v1/jobs')).json()).find(j => j.id === job.id)?.state).toBe('complete');
  await expect(page.locator('#backup')).toBeVisible();
});

test('protected settings download and import preview use the real service without applying', async ({ page }) => {
  await ready(page); await page.locator('[data-tab=settings]').click();
  await page.locator('#settings details > summary').last().click();
  await page.getByRole('button', { name: /export settings with encryption|экспорт настроек с шифрованием/i }).click();
  await page.locator('#transfer-form [name=password]').fill('preview-only-settings-password');
  const downloadPending = page.waitForEvent('download'); await page.locator('#transfer-submit').click();
  const download = await downloadPending; const file = await download.path();
  await page.getByRole('button', { name: /import settings|импорт настроек/i }).click();
  await page.locator('#transfer-form [name=file]').setInputFiles(file);
  await page.locator('#transfer-form [name=password]').fill('preview-only-settings-password');
  await page.locator('#transfer-submit').click();
  await expect(page.locator('#transfer-preview')).toBeVisible(); await expect(page.locator('#transfer-confirm')).toBeVisible();
  await expect(page.locator('#transfer-form [name=password]')).toHaveValue('');
  await page.keyboard.press('Escape'); await expect(page.locator('#transfer-dialog')).not.toBeVisible();
  await expect(page.locator('#storage-list .row')).toHaveCount(1);
});

test('security headers, embedded icons and no third-party browser calls', async ({ page }) => {
  const remote = []; page.on('request', r => { const u = new URL(r.url()); if (u.protocol.startsWith('http') && !['127.0.0.1', 'localhost'].includes(u.hostname)) remote.push(r.url()); });
  const response = await page.goto('/'); expect(response.headers()['content-security-policy']).toContain("frame-ancestors 'none'");
  await expect(page.locator('#users-list input')).toHaveCount(2);
  const icons = await page.request.get('/icons.svg'); expect(icons.headers()['content-type']).toContain('image/svg+xml');
  expect(await icons.text()).toContain('<symbol id="game"'); expect(remote).toEqual([]);
});

for (const style of ['gaming', 'simple']) for (const language of ['en', 'ru']) for (const theme of ['light', 'dark']) for (const width of [360, 390, 768, 1280, 1440]) {
  test(`layout ${style} ${language} ${theme} ${width}`, async ({ page }) => {
    await page.setViewportSize({ width, height: 960 });
    await page.addInitScript(({ language, theme, style }) => { localStorage.setItem('language', language); localStorage.setItem('theme', theme); localStorage.setItem('ui_style', style); }, { language, theme, style });
    await ready(page); await page.locator('#all-users').check();
    await expect(page.locator('html')).toHaveAttribute('lang', language); await expect(page.locator('html')).toHaveAttribute('data-style', style);
    for (const section of ['backup', 'restore', 'settings']) {
      await page.locator(`[data-tab=${section}]`).click();
      const layout = await page.evaluate(() => ({ width: innerWidth, scroll: document.documentElement.scrollWidth, overflowing: [...document.querySelectorAll('body *')].filter(e => { const r = e.getBoundingClientRect(); return r.width && r.right > innerWidth + 1; }).slice(0, 8).map(e => ({ element: e.tagName, id: e.id, class: String(e.className) })) }));
      expect(layout.scroll, `${section}: ${JSON.stringify(layout)}`).toBeLessThanOrEqual(layout.width);
      await expect(page.locator(`#${section} h1`)).toBeVisible();
    }
    await page.locator('[data-tab=backup]').click();
    await page.screenshot({ path: `test-results/screenshots/${style}-${language}-${theme}-${width}.png`, fullPage: true });
    const missing = await page.locator('input:not([type=checkbox]), select').evaluateAll(inputs => inputs.filter(i => !i.labels?.length && !i.getAttribute('aria-label')).map(i => i.id || i.name));
    expect(missing).toEqual([]);
  });
}
