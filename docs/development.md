# Parser generation and validation

Use `script/tree-sitter` to run the CLI that matches the Web runtime pinned in `package.json`.
The script downloads the matching release binary or builds it with Cargo.

## Regenerate the parser

After editing `grammar.js`, `tree-sitter.json`, `src/scanner.c` or a corpus case, run `bun run build/ci`.
Commit the generated files under `src/`. The build uses the corpus to profile the parse table.
The scanner token order must match the grammar's `externals` list.

## Check the grammar

Run `bun run verify`, then run the relevant tests.

```sh
bun wb test test/unit/corpus.test.ts
bun wb test test/unit/wasm.test.ts
bun wb test test/unit/differential.test.ts
bun wb test test/unit/performance.test.ts
```

The differential test runs locally generated probes with the Zsh version pinned in `mise.toml`.
It compares the command names, probe identifiers and argument counts with the Wasm tree.

## Check open-source scripts

`script/parse-examples --check` parses scripts from Oh My Zsh, Prezto, Powerlevel10k and
zsh-autosuggestions without executing them. It caches Git objects in `.tmp/pinned/` and exports the
pinned commits into a fresh directory on each run. It skips the vendored copy of zsh-autosuggestions
in Oh My Zsh. The known-failure paths start with the project name and are relative to its pinned commit.

After reviewing any changed results, run `script/parse-examples` to refresh
`script/known-failures.txt` and review the diff. A timeout fails either command.

## Browser and Workers checks

Install Chromium with `bun playwright install chromium` once before running
`bun wb test test/unit/web.browser.test.ts`. Run `bun wb test test/unit/workers.test.ts`
to exercise both Workers compatibility modes.
