import { spawnSync } from 'node:child_process';

import { expect, test } from 'vitest';

import { parse } from '../helpers/parser.js';

// Each word yields one argument. Quoted command substitutions run an extra
// probe, while identical text inside single quotes must stay data.
const words = [
  'plain',
  "'two words'",
  '"$value"',
  '"${(q)value}"',
  '"${${value}:h}"',
  '"$(probe nested one two)"',
  "'$(probe data)'",
  '"${(j:,:)items}"',
  '"$((3-1))"',
  '"${+commands[ls]}"',
  'prefix"${value}"',
  '"file.$$.tmp"',
  '"${items[(i)foo]}"',
];

test('matches the commands Zsh runs and their argument counts', () => {
  const script = words.flatMap((left, i) => words.map((right, j) => `probe p${i}_${j} ${left} ${right}\n`)).join('');
  // Standard error survives command substitution. Execute only these local
  // probes, never the downloaded example scripts.
  const shell = spawnSync('zsh', ['-f'], {
    input: `value="/some path/value"
items=(foo bar)
probe() { print -ru2 -- "probe $1 $#"; }
${script}`,
    encoding: 'utf8',
    timeout: 5000,
  });
  expect(shell.status, shell.error?.message ?? shell.stderr).toBe(0);
  const tree = parse(script);
  try {
    expect(tree.rootNode.hasError).toBe(false);
    const commands = tree.rootNode.descendantsOfType('command').map((command) => {
      const args = command.childrenForFieldName('argument');
      return `${command.childForFieldName('name')?.text} ${args[0]?.text} ${args.length}`;
    });
    expect(commands.toSorted()).toEqual(shell.stderr.trim().split('\n').toSorted());
  } finally {
    tree.delete();
  }
});
