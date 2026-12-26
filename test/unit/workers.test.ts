import path from 'node:path';

import { afterAll, beforeAll, expect, test } from 'vitest';
import { createTestHarness, type TestHarness } from 'wrangler';

const configs = {
  'tree-sitter-zsh-test': 'wrangler.jsonc',
  'tree-sitter-zsh-test-no-nodejs-compat': 'wrangler.no-nodejs-compat.jsonc',
};

let server: TestHarness | undefined;

beforeAll(async () => {
  server = createTestHarness({
    workers: Object.values(configs).map((config) => ({
      configPath: path.join(import.meta.dirname, '../fixtures/worker', config),
    })),
  });
  await server.listen();
}, 120_000);

afterAll(async () => {
  await server?.close();
});

test.each(Object.keys(configs))('parses Zsh globs from precompiled modules in %s', async (name) => {
  const response = await server!
    .getWorker(name)
    .fetch('http://localhost/', { method: 'POST', body: 'print **/*.log(.N)\n' });
  expect(await response.text()).toBe(
    '(program (command name: (command_name (word)) argument: (concatenation (glob_pattern) (zsh_glob_qualifier))))'
  );
});
