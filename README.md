# @willbooster/tree-sitter-zsh

[![npm version](https://img.shields.io/npm/v/@willbooster/tree-sitter-zsh.svg)](https://www.npmjs.com/package/@willbooster/tree-sitter-zsh)
[![license](https://img.shields.io/npm/l/@willbooster/tree-sitter-zsh.svg)](https://www.npmjs.com/package/@willbooster/tree-sitter-zsh)
[![Test](https://github.com/WillBooster/tree-sitter-zsh/actions/workflows/test.yml/badge.svg)](https://github.com/WillBooster/tree-sitter-zsh/actions/workflows/test.yml)
[![Test rust](https://github.com/WillBooster/tree-sitter-zsh/actions/workflows/test-rust.yml/badge.svg)](https://github.com/WillBooster/tree-sitter-zsh/actions/workflows/test-rust.yml)
[![semantic-release](https://img.shields.io/badge/%20%20%F0%9F%93%A6%F0%9F%9A%80-semantic--release-e10079.svg)](https://github.com/semantic-release/semantic-release)
[![wbfy](https://img.shields.io/badge/wbfy-22.13.0-1e90ff.svg)](https://github.com/WillBooster/shared/tree/main/packages/wbfy)
[![crates.io](https://img.shields.io/crates/v/willbooster-tree-sitter-zsh.svg)](https://crates.io/crates/willbooster-tree-sitter-zsh)

Zsh grammar for [Tree-sitter](https://github.com/tree-sitter/tree-sitter). The grammar and external scanner
are adapted from [georgeharker/tree-sitter-zsh](https://github.com/georgeharker/tree-sitter-zsh/tree/77eee01fa3226133e7ae49c2297de558ebb75df0).
This repository inherits its build and validation tools from
[WillBooster/tree-sitter-bash](https://github.com/WillBooster/tree-sitter-bash), a fork of
[tree-sitter/tree-sitter-bash](https://github.com/tree-sitter/tree-sitter-bash).

We are grateful to Max Brunsfeld, Amaan Qureshi, George Harker and the other contributors to these projects.
This is an independent WillBooster adaptation. It is not an official release of those projects.
The upstream [MIT license](LICENSE) applies.

## Scope

The parser reads a complete Zsh source file. It recognizes constructs such as nested parameter expansions,
glob qualifiers, anonymous functions with arguments and short loops. It does not run the script, expand aliases
or track the effects of `setopt` at runtime.

We prioritize correct trees for open-source scripts pinned in [script/parse-examples](script/parse-examples),
then a small WebAssembly build and fast parsing. The [known failures](script/known-failures.txt) list files
that produce `ERROR` or `MISSING` nodes. A clean parse can still have the wrong structure. When reporting
a problem, include the repository, commit, file, line and license of an example where it occurs.

## Usage

### JavaScript

Install the grammar and the WillBooster runtime together. The grammar accepts runtime versions in the range
`^33.4.0 || ^34.0.0 || ^36.0.3 || ^38.0.0 || ^47.0.0 || ^52.0.2 || ^55.0.0 || ^56.0.0`
and is tested with 55.0.0.

```sh
npm install @willbooster/tree-sitter-zsh @willbooster/web-tree-sitter@^55.0.0
```

In Node.js or Bun, resolve the Wasm file from the installed package.

```js
import { fileURLToPath } from 'node:url';

import { Language, Parser } from '@willbooster/web-tree-sitter';

const wasmPath = fileURLToPath(import.meta.resolve('@willbooster/tree-sitter-zsh/tree-sitter-zsh.wasm'));
await Parser.init();
const parser = new Parser();
try {
  parser.setLanguage(await Language.load(wasmPath));
  const tree = parser.parse('print -r -- "${(q)file}" **/*.log(.om[1,5])\n');
  try {
    console.log(tree.rootNode.toString());
  } finally {
    tree.delete();
  }
} finally {
  parser.delete();
}
```

For browsers, pass the runtime URL to `Parser.init({ locateFile: () => runtimeUrl })` and the grammar URL
to `Language.load`. In Cloudflare Workers, import both Wasm modules at build time as in the
[Worker example](test/fixtures/worker/index.js).

### Rust

Use the [WillBooster runtime](https://crates.io/crates/willbooster-tree-sitter) with the
[Zsh crate](https://crates.io/crates/willbooster-tree-sitter-zsh). Cargo builds the bundled parser and
external scanner with a C11 compiler.

```sh
cargo add willbooster-tree-sitter@55.0.0 --rename tree-sitter
cargo add willbooster-tree-sitter-zsh --rename tree-sitter-zsh
```

```rust
let mut parser = tree_sitter::Parser::new();
parser.set_language(&tree_sitter_zsh::LANGUAGE.into()).unwrap();
let tree = parser.parse("print -r -- \"${(q)file}\" **/*.log(.om[1,5])\n").unwrap();
assert!(!tree.root_node().has_error());
```

## Development

Run `cargo test --locked` to check the Rust binding and its example.

Build the grammar locally from the repository root.

```sh
mise install
bun install --frozen-lockfile
bun run build-wasm
```

See [parser generation and validation](docs/development.md) and the Zsh manuals on
[shell grammar](https://zsh.sourceforge.io/Doc/Release/Shell-Grammar.html) and
[expansion](https://zsh.sourceforge.io/Doc/Release/Expansion.html).
