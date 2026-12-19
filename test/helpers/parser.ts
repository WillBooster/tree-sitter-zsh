import fs from 'node:fs';
import path from 'node:path';

import { Language, Parser, type Tree } from '@willbooster/web-tree-sitter';

import { generationInputMtime } from './generationInputs.js';

const root = path.join(import.meta.dirname, '../..');
const wasmPath = path.join(root, 'tree-sitter-zsh.wasm');

export function isWasmStale(): boolean {
  const sources = ['grammar.js', 'src/parser.c', 'src/scanner.c', 'src/tree_sitter/parser.h'].map(
    (name) => fs.statSync(path.join(root, name)).mtimeMs
  );
  return Math.max(generationInputMtime(root), ...sources) > fs.statSync(wasmPath).mtimeMs;
}

await Parser.init();
const parser = new Parser().setLanguage(await Language.load(wasmPath));

export function parse(script: string): Tree {
  const tree = parser.parse(script);
  if (!tree) throw new Error('The parser returned no tree');
  return tree;
}
