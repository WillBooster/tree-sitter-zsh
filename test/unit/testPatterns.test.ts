import { expect, test } from 'vitest';

import { parse } from '../helpers/parser.js';

test.each(['$prefix(| *)', '(|$prefix *)'])('keeps the full grouped test pattern %s', (pattern) => {
  const tree = parse(`[[ $name = ${pattern} && -n $path ]]`);
  try {
    expect(tree.rootNode.hasError).toBe(false);
    expect(tree.rootNode.descendantsOfType('concatenation').map((node) => node.text)).toEqual([pattern]);
  } finally {
    tree.delete();
  }
});
