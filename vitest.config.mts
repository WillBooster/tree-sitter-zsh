import { playwright } from '@vitest/browser-playwright';
import { defineConfig } from 'vitest/config';

const BrowserTests = 'test/unit/**/*.browser.test.ts';

export default defineConfig({
  test: {
    globals: true,
    maxWorkers: 2,
    projects: [
      {
        extends: true,
        test: {
          name: 'node',
          // Wasm tier-up during timing samples makes the performance tests compare different compiler tiers.
          execArgv: ['--no-liftoff'],
          globalSetup: 'test/helpers/installCli.ts',
          include: ['test/unit/**/*.test.ts'],
          exclude: [BrowserTests],
        },
      },
      {
        extends: true,
        test: {
          name: 'browser',
          include: [BrowserTests],
          browser: {
            enabled: true,
            headless: true,
            instances: [{ browser: 'chromium' }],
            provider: playwright(),
          },
        },
      },
    ],
  },
});
