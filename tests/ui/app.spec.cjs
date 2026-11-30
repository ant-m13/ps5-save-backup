const { test, expect } = require('@playwright/test');

test('three sections, backup, verification and settings use the real API', async ({ page }) => {
  const errors = []; page.on('pageerror', e => errors.push(e.message));
  await page.goto('/');
  await expect(page.locator('#backup-submit')).toBeEnabled();
  await expect(page.locator('nav button')).toHaveCount(3);
  await page.locator('#backup-submit').click();
  await expect(page.locator('#notice')).toContainText(/queued|очереди/i);
  await page.locator('[data-tab=restore]').click();
  await expect(page.locator('#archive-list article').first()).toBeVisible();
  await page.locator('#archive-list button').first().click();
  await page.locator('[data-tab=settings]').click();
  await expect(page.locator('#storage-list .row')).toHaveCount(1);
  await page.locator('#settings-form [name=device_name]').fill('Synthetic console');
  await page.locator('#settings-form button[type=submit]').click();
  await expect(page.locator('#notice')).toContainText(/saved|сохранены/i);
  expect(errors).toEqual([]);
});

test('storage dialog is keyboard accessible and supports protocol-specific fields', async ({ page }) => {
  await page.goto('/'); await page.locator('[data-tab=settings]').click();
  await page.locator('#add-storage').click();
  await expect(page.locator('#storage-dialog')).toBeVisible();
  await page.locator('#storage-type').selectOption('smb');
  await expect(page.locator('#storage-fields [name=share]')).toBeVisible();
  await expect(page.locator('#storage-fields [name=encryption]')).toBeVisible();
  await page.locator('#storage-type').selectOption('yandex');
  await expect(page.locator('#storage-fields [name=token]')).toHaveAttribute('type', 'password');
  await page.keyboard.press('Escape'); await expect(page.locator('#storage-dialog')).not.toBeVisible();
  await page.keyboard.press('Tab'); expect(await page.evaluate(() => document.activeElement !== document.body)).toBeTruthy();
});

test('security headers and no third-party browser calls', async ({ page }) => {
  const remote = [];
  page.on('request', r => { const u = new URL(r.url()); if (u.protocol.startsWith('http') && !['127.0.0.1', 'localhost'].includes(u.hostname)) remote.push(r.url()); });
  const response = await page.goto('/');
  expect(response.headers()['content-security-policy']).toContain("frame-ancestors 'none'");
  await expect(page.locator('#backup-submit')).toBeEnabled();
  expect(remote).toEqual([]);
});

for (const language of ['en', 'ru']) for (const theme of ['light', 'dark']) for (const width of [360, 390, 768, 1280, 1440]) {
  test(`layout ${language} ${theme} ${width}`, async ({ page }) => {
    await page.setViewportSize({ width, height: 960 });
    await page.addInitScript(({ language, theme }) => { localStorage.setItem('language', language); localStorage.setItem('theme', theme); }, { language, theme });
    await page.goto('/'); await expect(page.locator('#backup-submit')).toBeEnabled();
    await expect(page.locator('html')).toHaveAttribute('lang', language);
    for (const section of ['backup', 'restore', 'settings']) {
      await page.locator(`[data-tab=${section}]`).click();
      const layout = await page.evaluate(() => ({ width: innerWidth, scroll: document.documentElement.scrollWidth, overflowing: [...document.querySelectorAll('body *')].filter(e => { const r = e.getBoundingClientRect(); return r.width && r.right > innerWidth + 1; }).slice(0, 8).map(e => ({ element: e.tagName, id: e.id, class: e.className })) }));
      expect(layout.scroll, `${section}: ${JSON.stringify(layout)}`).toBeLessThanOrEqual(layout.width);
      await expect(page.locator(`#${section} h1`)).toBeVisible();
    }
    await page.locator('[data-tab=backup]').click();
    await page.screenshot({ path: `test-results/screenshots/${language}-${theme}-${width}.png`, fullPage: true });
    const missing = await page.locator('input:not([type=checkbox]), select').evaluateAll(inputs => inputs.filter(i => !i.labels?.length && !i.getAttribute('aria-label')).map(i => i.id || i.name));
    expect(missing).toEqual([]);
  });
}
