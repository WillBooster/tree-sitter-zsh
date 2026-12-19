import { expect, test } from 'vitest';

import { parse } from '../helpers/parser.js';

test('keeps a pipeline inside its function and outside the next logical list', () => {
  const tree = parse(`function collect {
  read_data | sort | uniq
}
function validate {
  check 2>/dev/null | grep ok || return 1
  enabled && fetch 2>&1 | filter 2>/dev/null | print_result
}
`);
  try {
    expect(tree.rootNode.hasError).toBe(false);
    const functions = tree.rootNode.descendantsOfType('function_definition');
    expect(functions.map((node) => node.childForFieldName('name')?.text)).toEqual(['collect', 'validate']);
    expect(tree.rootNode.descendantsOfType('pipeline').map((node) => node.text)).toEqual([
      'read_data | sort | uniq',
      'check 2>/dev/null | grep ok',
      'fetch 2>&1 | filter 2>/dev/null | print_result',
    ]);
  } finally {
    tree.delete();
  }
});
