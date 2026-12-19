import { Language, Parser } from '@willbooster/web-tree-sitter';
import runtime from '@willbooster/web-tree-sitter/web-tree-sitter.wasm';

import zsh from '../../../tree-sitter-zsh.wasm';

let language;

export default {
  async fetch(request) {
    language ??= Parser.init({ wasmModule: runtime }).then(() => Language.load(zsh));
    const grammar = await language;
    const parser = new Parser().setLanguage(grammar);
    try {
      const tree = parser.parse(await request.text());
      try {
        return new Response(tree.rootNode.toString());
      } finally {
        tree.delete();
      }
    } finally {
      parser.delete();
    }
  },
};
