const { defineConfig } = require('@playwright/test');
module.exports = defineConfig({
  testDir: './tests/ui', timeout: 30000, workers: 1,
  reporter: [['list'], ['html', { open: 'never' }]],
  use: { baseURL: process.env.SB_UI_URL || 'http://127.0.0.1:18083', trace: 'retain-on-failure' },
  outputDir: 'test-results',
  webServer: process.env.SB_UI_EXTERNAL ? undefined : { command: 'python3 scripts/preview.py --port 18083', url: 'http://127.0.0.1:18083', reuseExistingServer: false, timeout: 30000 },
});
