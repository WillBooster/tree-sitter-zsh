/// <reference types="vite/client" />
import { Language, Parser } from '@willbooster/web-tree-sitter';
import runtimeUrl from '@willbooster/web-tree-sitter/web-tree-sitter.wasm?url';
import { expect, test } from 'vitest';

import zshUrl from '../../tree-sitter-zsh.wasm?url';

test('loads the Wasm grammar over HTTP and parses Zsh expansion flags', async () => {
  await Parser.init({ locateFile: () => runtimeUrl });
  const parser = new Parser().setLanguage(await Language.load(zshUrl));
  try {
    const tree = parser.parse('print ${(q)path}\n');
    try {
      expect(tree?.rootNode.hasError).toBe(false);
      expect(tree?.rootNode.descendantsOfType('expansion_flags').map((node) => node.text)).toEqual(['(q)']);
    } finally {
      tree?.delete();
    }
  } finally {
    parser.delete();
  }
});
