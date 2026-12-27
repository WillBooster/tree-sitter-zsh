import { expect, test } from 'vitest';

import { isWasmStale, parse } from '../helpers/parser.js';

test('uses a Wasm build of the current parser', () => {
  expect(isWasmStale(), 'generation inputs or src/ changed after the Wasm build; run `bun run build/ci`').toBe(false);
});

test.each([
  ['nested Zsh expansions', (words: number) => 'print -r -- "${(q)${file}:h}"\n'.repeat(words / 4)],
  ['unfinished arithmetic openers', (words: number) => 'echo $((1+\n'.repeat(words / 4) + '1\n', true],
  ['words that concatenate with strings', (words: number) => `echo ${'a"b"; '.repeat(words)}\n`],
  ['a line after a line continuation', (words: number) => `x \\\n${'a"b" '.repeat(words)}\n`],
  ['open heredoc bodies with expansions', (words: number) => `cat <<EOF\n${'$x '.repeat(words)}\nEOF\n`],
  ['unfinished command substitutions in strings after words', (words: number) => 'x}"$(\n'.repeat(words / 4), true],
  [
    'unfinished command substitutions in strings after comments',
    (words: number) => 'x}#<<E\n"$(\n'.repeat(words / 4),
    true,
  ],
  ['unfinished expansions after glob characters', (words: number) => 'x}*${"$(\n'.repeat(words / 4), true],
  [
    'unfinished heredoc operators before command substitutions',
    (words: number) => `"\${a$}\${n{+\n-t<<$(${']'.repeat(words)}-"`,
    true,
  ],
  ['unfinished subscripts', (words: number) => 'a['.repeat(words), true],
  ['operators in an unfinished subscript', (words: number) => `"\${n[f ${'^&<<{'.repeat(words / 4)}`, true],
  ['empty blocks without separators', (words: number) => '{}'.repeat(words), true],
  ['unmatched double parentheses in a function', (words: number) => `a() {\n${'))'.repeat(words)}`, true],
  ['unfinished conditions in a case statement', (words: number) => `case x in ${'[[ ( '.repeat(words / 4)}`, true],
])('parses large %s inputs with proportional growth', { timeout: 60_000 }, (_, script, incomplete = false) => {
  const small = script(4000);
  const large = script(40_000);
  parseCpuTime(small, incomplete);
  parseCpuTime(large, incomplete);
  const samples = [];
  let passing = 0;
  // Time each pair back to back because independent minima can mix Wasm compilation tiers.
  for (let run = 0; run < 5 && passing < 3; run++) {
    const smallTime = parseCpuTime(small, incomplete);
    const largeTime = parseCpuTime(large, incomplete);
    const ratio = largeTime / smallTime;
    samples.push({ smallTime, largeTime, ratio });
    if (ratio < 18) passing++;
  }
  expect(passing, `parse CPU microseconds: ${JSON.stringify(samples)}`).toBe(3);
});

function parseCpuTime(script: string, incomplete: boolean): number {
  const start = process.threadCpuUsage();
  let parses = 0;
  let elapsed = 0;
  let errors = 0;
  // Linux thread CPU accounting can advance in millisecond steps. Batch short parses so the fastest
  // sample cannot win by falling between accounting updates and distort the growth ratio.
  do {
    const tree = parse(script);
    if (!incomplete && tree.rootNode.hasError) errors++;
    tree.delete();
    parses++;
    const { system, user } = process.threadCpuUsage(start);
    elapsed = system + user;
  } while (elapsed < 50_000);
  expect(errors).toBe(0);
  return elapsed / parses;
}
