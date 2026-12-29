/**
 * @file Zsh grammar for tree-sitter
 * @author Max Brunsfeld <maxbrunsfeld@gmail.com>
 * @author Amaan Qureshi <amaanq12@gmail.com>
 * @author George Harker <george@georgeharker.com>
 * @license MIT
 */

// @ts-check

const { grammar, alias, choice, field, optional, prec, repeat, repeat1, seq, sym, token } =
  /** @type {typeof globalThis & import('@willbooster/web-tree-sitter/dsl').DSL} */ (globalThis);

/** @typedef {import('@willbooster/web-tree-sitter/dsl').RuleOrLiteral} RuleOrLiteral */

// Characters that end a run of plain text in a word
const WORD_BREAKS = String.raw`\s'"<>{}\[\]()\x60$|&;*?\\`;

const PLAIN_CHARACTER = new RegExp(`[^${WORD_BREAKS}]`);
// Braces without a comma or a range are literal: `{}`, `@{upstream}`.
const LITERAL_BRACES = new RegExp(`\\{[^,.${WORD_BREAKS}]*\\}`);

const GLOB_OPERATOR = choice(
  /[*?]/,
  // oxlint-disable-next-line no-useless-escape -- Tree-sitter's regex parser requires the escaped opening bracket.
  /\[[!^]?\]?(\[:[a-z]+:\]|\\.|[^\[\]\\\s'"$`])*\]/
);

// Unlike C, Zsh binds shifts and bitwise operators tighter than `**`: `1 << 3 - 1` is 7.
const PREC = {
  ASSIGN: 1,
  TERNARY: 2,
  LOGICAL_OR: 3,
  LOGICAL_AND: 4,
  EQUALITY: 5,
  COMPARE: 6,
  ADD: 7,
  MULTIPLY: 8,
  EXPONENT: 9,
  BITWISE_OR: 10,
  BITWISE_XOR: 11,
  BITWISE_AND: 12,
  SHIFT: 13,
  PREFIX: 17,
  POSTFIX: 18,
};

/** @type {[operators: [string, ...string[]], precedence: number, associativity?: 'left' | 'right'][]} */
const ARITHMETIC_OPERATORS = [
  [['=', '+=', '-=', '*=', '/=', '%=', '**=', '<<=', '>>=', '&=', '^=', '|=', '&&=', '||='], PREC.ASSIGN, 'right'],
  [['||'], PREC.LOGICAL_OR],
  [['&&'], PREC.LOGICAL_AND],
  [['==', '!='], PREC.EQUALITY],
  [['<', '>', '<=', '>='], PREC.COMPARE],
  [['+', '-'], PREC.ADD],
  [['*', '/', '%'], PREC.MULTIPLY],
  [['**'], PREC.EXPONENT, 'right'],
  [['|'], PREC.BITWISE_OR],
  [['^'], PREC.BITWISE_XOR],
  [['&'], PREC.BITWISE_AND],
  [['<<', '>>'], PREC.SHIFT],
];

// oxlint-disable-next-line unicorn/prefer-module -- Tree-sitter loads grammar.js as CommonJS.
module.exports = grammar({
  name: 'zsh',

  inline: ($) => [
    $._terminator,
    $._if_end,
    $._case_pattern,
    $._case_termination,
    $._parenthesized_function_rest,
    $._redirect,
    $._arithmetic_operand,
    $._arithmetic_part,
    $._quoted_or_expansion,
    $._expansion,
    $._range_bound,
    $._operand_part,
    $._parameter,
  ],

  // Keep this list in the same order as enum TokenType in src/scanner.c.
  externals: () => [
    sym('_concat'),
    sym('_word_end'),
    sym('_newline'),
    sym('_short_body_start'),
    sym('_in_after_newline'),
    sym('variable_name'),
    sym('_empty_value'),
    sym('_private'),
    sym('_function_names_start'),
    sym('file_descriptor'),
    sym('_block_start'),
    sym('_block_end'),
    sym('_block_else'),
    sym('_block_elif'),
    sym('_case_open'),
    sym('_case_pattern_start'),
    sym('heredoc_start'),
    sym('_indented_heredoc_start'),
    sym('_heredoc_body_start'),
    sym('heredoc_content'),
    sym('heredoc_end'),
    sym('_glob_group'),
    sym('zsh_glob_qualifier'),
    sym('zsh_glob_modifier'),
    sym('zsh_extended_glob_flags'),
    sym('_brace_range_start'),
    sym('_word_brace_start'),
    sym('_word_brace_end'),
    sym('_string_start'),
    sym('_string_end'),
    sym('_backquote_start'),
    sym('_backquote_end'),
    sym('_process_start'),
    sym('_dollar'),
    sym('_literal_dollar'),
    sym('_expansion_start'),
    sym('_expansion_end'),
    sym('_command_start'),
    sym('_command_end'),
    sym('_arithmetic_expansion_start'),
    sym('_bracket_arithmetic_start'),
    sym('expansion_style'),
    sym('_hash_parameter'),
    sym('default_operator'),
    sym('pattern_operator'),
    sym('substitute_operator'),
    sym('_substitute_separator'),
    sym('array_operator'),
    sym('_substring_operator'),
    sym('_modifier'),
    sym('_modifier_substitute_start'),
    sym('_modifier_substitute_end'),
    sym('_subscript_start'),
    sym('_subscript_text_start'),
    sym('_subscript_end'),
    sym('_subscript_flags'),
    sym('_subscript_pattern_flags'),
    sym('array_star'),
    sym('array_at'),
    sym('_arithmetic_command_start'),
    sym('_arithmetic_close'),
    sym('_arithmetic_end'),
    sym('_arithmetic_call_start'),
    sym('arithmetic_char_code'),
    sym('test_operator'),
    sym('_test_logical_operator'),
    sym('_test_arithmetic_operator'),
    sym('_test_pattern_operator'),
    sym('_text'),
    sym('__error_recovery'),
  ],

  // `scan_boundary` in src/scanner.c returns `_concat` only where the open construct is a word or an operand, whatever
  // tokens are valid.
  mergeableExternals: () => [sym('_concat'), sym('_short_body_start')],

  extras: ($) => [$.comment, $.heredoc_body, /\s/, /\\\r?\n/],

  word: ($) => $.word,

  rules: {
    program: ($) => optional($._statements),

    // Where the last statement has no terminator, the scanner returns an empty one.
    _statements: ($) => repeat1(choice(seq($._statement, $._terminator), ';')),

    _separator: () => choice(';', sym('_newline')),

    _terminator: ($) => choice($._separator, '&', '&!', '&|'),

    _statement: ($) => choice($._pipeline_element, $.pipeline, $.list),

    _pipeline_element: ($) => choice($._statement_not_block, $.compound_statement),

    _statement_not_block: ($) =>
      choice(
        $.command,
        $.variable_assignment,
        $.declaration_command,
        $.unset_command,
        $.redirected_statement,
        $.negated_command,
        $.timed_command,
        $.coprocess_statement,
        $.function_definition,
        $._unredirected_statement
      ),

    _unredirected_statement: ($) =>
      choice(
        $.test_command,
        $.subshell,
        $.if_statement,
        $.for_statement,
        $.terse_for_statement,
        $.c_style_for_statement,
        $.foreach_statement,
        $.while_statement,
        $.repeat_statement,
        $.select_statement,
        $.case_statement
      ),

    list: ($) => prec.left(1, seq($._statement, choice('&&', '||'), $._statement)),

    pipeline: ($) => prec.left(3, seq($._pipeline_element, repeat1(seq(choice('|', '|&'), $._pipeline_element)))),

    // `!` and `coproc` apply to the whole pipeline.
    negated_command: ($) => prec.right(2, seq('!', optional(choice($._pipeline_element, $.pipeline)))),

    timed_command: ($) => prec.right(2, seq('time', optional(choice($._pipeline_element, $.pipeline)))),

    coprocess_statement: ($) => prec.right(2, seq('coproc', field('command', choice($._pipeline_element, $.pipeline)))),

    redirected_statement: ($) =>
      prec.left(
        6,
        choice(
          seq(
            field('body', choice($._unredirected_statement, $.compound_statement)),
            repeat1(field('redirect', $._redirect))
          ),
          // `<file while read line; do ...; done`
          seq(
            $._command_prefixes,
            field('body', choice($._unredirected_statement, $.compound_statement)),
            repeat(field('redirect', $._redirect))
          )
        )
      ),

    command: ($) =>
      prec.right(
        -1,
        choice(
          seq(
            optional($._command_prefixes),
            field('name', $.command_name),
            repeat(choice(field('argument', $._ended_word), field('redirect', $._redirect)))
          ),
          // Assignments and redirections without a command. One assignment alone is a `variable_assignment`.
          seq($._command_prefixes, $._command_prefix),
          field('redirect', $._redirect)
        )
      ),

    _command_prefixes: ($) => prec.left(7, seq(optional($._command_prefixes), $._command_prefix)),

    _command_prefix: ($) => prec(7, choice($.variable_assignment, field('redirect', $._redirect))),

    command_name: ($) => $._ended_word,

    declaration_command: ($) =>
      prec.right(
        -1,
        seq(
          optional($._command_prefixes),
          choice(
            'declare',
            'typeset',
            'export',
            'readonly',
            'local',
            alias(sym('_private'), 'private'),
            'integer',
            'float'
          ),
          repeat(choice($.variable_assignment, field('argument', $._ended_word), field('redirect', $._redirect)))
        )
      ),

    unset_command: ($) =>
      prec.right(
        -1,
        seq(
          choice('unset', 'unsetenv'),
          repeat(choice(field('argument', $._ended_word), field('redirect', $._redirect)))
        )
      ),

    variable_assignment: ($) =>
      seq(
        field('name', choice(sym('variable_name'), $.subscript)),
        token.immediate(choice('=', '+=')),
        choice(
          endedWord(field('value', choice($._word, alias($._hash_word, $.word)))),
          field('value', choice($.array, sym('_empty_value')))
        )
      ),

    subscript: ($) => seq(field('name', sym('variable_name')), $._subscript),

    array: ($) => seq('(', repeat(choice($._ended_word, ';')), ')'),

    for_statement: ($) => seq('for', $._loop_words, field('body', $._loop_body)),

    select_statement: ($) =>
      seq('select', choice(seq($._loop_words, field('body', $._loop_body)), seq($._loop_list, $._separated_loop_body))),

    terse_for_statement: ($) => seq('for', $._loop_list, $._separated_loop_body),

    foreach_statement: ($) =>
      seq(
        'foreach',
        choice($._loop_words, $._loop_list),
        choice(seq(optional(';'), field('body', $.do_group)), seq(field('body', optional($._statements)), 'end'))
      ),

    _loop_variables: ($) => repeat1(field('variable', alias($.word, sym('simple_variable_name')))),

    _loop_words: ($) =>
      seq(
        $._loop_variables,
        optional(seq(choice('in', alias(sym('_in_after_newline'), 'in')), repeat(field('value', $._ended_word)))),
        $._separator
      ),

    _loop_list: ($) => seq($._loop_variables, '(', repeat(field('value', $._ended_word)), ')'),

    _separated_loop_body: ($) => seq(optional(';'), field('body', $._loop_body)),

    _loop_body: ($) => choice($.do_group, $._short_body),

    c_style_for_statement: ($) =>
      seq(
        'for',
        sym('_arithmetic_command_start'),
        '((',
        field('initializer', $._optional_arithmetic_list),
        ';',
        field('condition', $._optional_arithmetic_list),
        ';',
        field('update', $._optional_arithmetic_list),
        alias(sym('_arithmetic_close'), '))'),
        $._separated_loop_body
      ),

    while_statement: ($) =>
      seq(
        choice('while', 'until'),
        choice(
          seq(field('condition', $._statements), field('body', $.do_group)),
          seq($._short_condition, field('body', $._short_body))
        )
      ),

    repeat_statement: ($) =>
      seq('repeat', field('count', $._ended_word), optional($._separator), field('body', $._loop_body)),

    do_group: ($) => seq('do', optional($._statements), 'done'),

    if_statement: ($) =>
      seq(
        'if',
        choice(
          seq(field('condition', $._statements), $._then, $._if_end),
          seq($._short_condition, field('body', $._short_body))
        )
      ),

    _then: ($) => seq('then', optional($._if_branch)),

    _if_branch: ($) => choice($._statements, seq(optional($._statements), alias($._bodyless_if, $.if_statement))),

    _bodyless_if: ($) => seq('if', field('condition', $._statements)),

    _if_end: ($) => seq(repeat($.elif_clause), optional($.else_clause), 'fi'),

    // The scanner returns the empty token where a body follows the condition without a separator.
    _short_condition: ($) => seq(field('condition', $._statement), sym('_short_body_start')),

    // `{ ... }` ends the statement, while a command without braces takes the operators after it: `&& c` belongs to the
    // loop in `while (( a )) { b } && c` but to the body in `while (( a )) b && c`.
    _short_body: ($) =>
      choice(prec(7, $.compound_statement), prec(-3, choice($._statement_not_block, $.pipeline, $.list))),

    elif_clause: ($) => seq('elif', $._statements, $._then),

    else_clause: ($) => seq('else', optional($._if_branch)),

    case_statement: ($) =>
      seq(
        'case',
        field('value', $._ended_word),
        $._case_start,
        repeat($.case_item),
        optional(alias($._last_case_item, $.case_item)),
        'esac'
      ),

    _case_start: () => seq(optional(';'), 'in', optional(';')),

    case_item: ($) => seq($._case_arm, $._case_termination, optional(';')),

    _last_case_item: ($) => $._case_arm,

    _case_arm: ($) =>
      seq(
        optional(seq(sym('_case_open'), '(')),
        $._case_pattern,
        repeat(seq('|', $._case_pattern)),
        ')',
        optional($._statements)
      ),

    _case_pattern: ($) => seq(sym('_case_pattern_start'), field('value', $._ended_operand)),

    _case_termination: () =>
      choice(
        field('termination', ';;'),
        field('fallthrough', choice(alias(';&', sym('case_fallthrough')), alias(';|', sym('case_test_next'))))
      ),

    function_definition: ($) =>
      prec.right(
        -1,
        choice(
          seq(
            choice(seq(optional('function'), '(', ')'), 'function'),
            field('body', $._function_body),
            repeat(choice(field('argument', $._ended_word), field('redirect', $._redirect)))
          ),
          seq(
            choice('function', sym('_function_names_start')),
            repeat1(field('name', $._ended_word)),
            choice(field('body', $._function_body), $._parenthesized_function_rest)
          ),
          seq(field('name', $._ended_word), $._parenthesized_function_rest)
        )
      ),

    _function_body: ($) =>
      choice($.compound_statement, alias($._function_subshell, $.subshell), $.test_command, $.if_statement),

    _function_subshell: ($) => seq('(', $._statements, ')'),

    // Any command can be the body only after `()`: words that follow `function a` directly are further names.
    _parenthesized_function_rest: ($) => prec.right(6, seq('(', ')', field('body', $._pipeline_element))),

    compound_statement: ($) => prec.right(seq($._block, optional($.always_clause))),

    always_clause: ($) => seq('always', field('always', $.compound_statement)),

    _block: ($) => seq(alias(sym('_block_start'), '{'), optional($._statements), $._block_close),

    _block_close: ($) =>
      choice(
        alias(sym('_block_end'), '}'),
        seq(alias(sym('_block_else'), '} else'), alias($._block, $.else_clause)),
        seq(alias(sym('_block_elif'), '} elif'), alias($._elif_block, $.elif_clause))
      ),

    _elif_block: ($) => seq($._short_condition, $._block),

    subshell: ($) => seq('(', optional($._statements), ')'),

    _redirect: ($) => choice($.file_redirect, $.herestring_redirect, $.heredoc_redirect),

    file_redirect: ($) => seq(optional(field('descriptor', sym('file_descriptor'))), $._file_redirect_target),

    _file_redirect_target: ($) => choice(seq($.redirect_operator, field('destination', $._ended_word)), '<&-', '>&-'),

    redirect_operator: () =>
      token.nonkeyword(
        choice('<', '>', '>>', '&>', '&>>', '<&', '>&', '>|', '<>', '>!', '>>|', '>>!', '&>|', '&>!', '&>>|', '&>>!')
      ),

    herestring_redirect: ($) => seq(optional(field('descriptor', sym('file_descriptor'))), '<<<', $._ended_word),

    heredoc_redirect: ($) => seq(optional(field('descriptor', sym('file_descriptor'))), $._heredoc_operator),

    _heredoc_operator: () =>
      choice(seq('<<', sym('heredoc_start')), seq('<<-', alias(sym('_indented_heredoc_start'), sym('heredoc_start')))),

    // The scanner starts a body at the end of the line that holds its `<<` operator.
    heredoc_body: ($) =>
      seq(
        sym('_heredoc_body_start'),
        repeat(choice(sym('heredoc_content'), endedWord($._expansion))),
        sym('heredoc_end')
      ),

    test_command: ($) =>
      choice(
        seq('[', optional($._test_condition), ']'),
        seq('[[', $._test_condition, ']]'),
        seq(sym('_arithmetic_command_start'), '((', optional($._arithmetic_list), alias(sym('_arithmetic_close'), '))'))
      ),

    _test_condition: ($) =>
      choice(
        $._ended_word,
        alias($._test_logical, $.binary_expression),
        alias($._test_binary, $.binary_expression),
        alias($._test_unary, $.unary_expression),
        alias($._test_group, $.parenthesized_expression)
      ),

    _test_logical: ($) =>
      choice(
        prec.left(1, seq(field('left', $._test_condition), field('operator', '||'), field('right', $._test_condition))),
        prec.left(2, seq(field('left', $._test_condition), field('operator', '&&'), field('right', $._test_condition))),
        prec.left(
          2,
          seq(
            field('left', $._test_condition),
            field('operator', alias(sym('_test_logical_operator'), sym('test_operator'))),
            field('right', $._test_condition)
          )
        )
      ),

    _test_unary: ($) =>
      choice(
        prec.right(3, seq(field('operator', '!'), $._test_condition)),
        seq(field('operator', sym('test_operator')), repeat1($._ended_word))
      ),

    _test_binary: ($) =>
      seq(
        field('left', $._ended_word),
        choice(
          seq(
            field(
              'operator',
              choice(sym('test_operator'), alias('<', sym('test_operator')), alias('>', sym('test_operator')))
            ),
            field('right', $._ended_word)
          ),
          seq(
            field('operator', alias(sym('_test_arithmetic_operator'), sym('test_operator'))),
            field('right', alias($._test_arithmetic, $.arithmetic_expansion))
          ),
          seq(
            field('operator', alias(sym('_test_pattern_operator'), sym('test_operator'))),
            field('right', $._ended_operand)
          )
        )
      ),

    _test_arithmetic: ($) =>
      seq(sym('_arithmetic_command_start'), '((', $._arithmetic_list, alias(sym('_arithmetic_close'), '))')),

    _test_group: ($) => seq('(', $._test_condition, ')'),

    _arithmetic_list: ($) => seq($._arithmetic, repeat(seq(token.nonkeyword(','), $._arithmetic))),

    // A missing part of `for ((;;))` is the empty token alone.
    _optional_arithmetic_list: ($) => choice($._arithmetic_list, sym('_arithmetic_end')),

    // The empty token after an expression makes its states independent of the construct around it.
    _arithmetic: ($) => seq($._arithmetic_expression, sym('_arithmetic_end')),

    _arithmetic_expression: ($) =>
      choice(
        endedWord($._arithmetic_operand),
        $.arithmetic_call,
        $.unary_expression,
        $.binary_expression,
        $.ternary_expression,
        $.postfix_expression,
        $.parenthesized_expression
      ),

    _arithmetic_operand: ($) =>
      choice(
        $._arithmetic_part,
        alias($._arithmetic_concatenation, $.concatenation),
        alias($._arithmetic_subscript, $.subscript)
      ),

    _arithmetic_concatenation: ($) => seq($._arithmetic_part, repeat1(seq(sym('_concat'), $._arithmetic_part))),

    _arithmetic_part: ($) =>
      choice(
        alias($._arithmetic_name, $.word),
        $.number,
        alias(token.nonkeyword('?'), $.word),
        alias(sym('_literal_dollar'), $.word),
        sym('arithmetic_char_code'),
        $.string,
        $._expansion
      ),

    _arithmetic_name: () => token.nonkeyword(/[A-Za-z_][A-Za-z0-9_]*|(\.[A-Za-z_][A-Za-z0-9_]*)+/),

    number: () =>
      token.nonkeyword(/0[xX][0-9A-Fa-f_]+|[0-9]+#[0-9A-Za-z@_]*|([0-9][0-9_]*\.?[0-9]*|\.[0-9]*)([eE][-+]?[0-9]+)?/),

    _arithmetic_subscript: ($) =>
      seq(
        field('name', choice(alias($._arithmetic_name, sym('variable_name')), sym('arithmetic_char_code'))),
        repeat1($._subscript)
      ),

    arithmetic_call: ($) =>
      seq(
        field('name', alias($._arithmetic_name, $.word)),
        alias(sym('_arithmetic_call_start'), '('),
        field('argument', optional($._arithmetic_list)),
        ')'
      ),

    unary_expression: ($) =>
      prec(PREC.PREFIX, seq(field('operator', operators('++', '--', '-', '+', '~', '!')), $._arithmetic_expression)),

    binary_expression: ($) =>
      choice(
        ...ARITHMETIC_OPERATORS.map(([literals, precedence, associativity = 'left']) =>
          prec[associativity](
            precedence,
            seq(
              field('left', $._arithmetic_expression),
              field('operator', operators(...literals)),
              field('right', $._arithmetic_expression)
            )
          )
        ),
        // Zsh reads the operators after it expands the text, so an expansion can hold one: `(( $a $operator $b ))` or
        // `(( $a $rest ))`.
        prec.right(
          PREC.ADD,
          seq(
            field('left', $._arithmetic_expression),
            field('operator', endedWord($._expansion)),
            optional(field('right', $._arithmetic_expression))
          )
        )
      ),

    ternary_expression: ($) =>
      prec.right(
        PREC.TERNARY,
        seq(
          field('condition', $._arithmetic_expression),
          token.nonkeyword('?'),
          field('consequence', $._arithmetic_expression),
          token.nonkeyword(':'),
          field('alternative', $._arithmetic_expression)
        )
      ),

    postfix_expression: ($) =>
      prec(PREC.POSTFIX, seq($._arithmetic_expression, field('operator', operators('++', '--')))),

    parenthesized_expression: ($) => seq('(', $._arithmetic_list, ')'),

    _ended_word: ($) => seq($._word, sym('_word_end')),

    _word: ($) => choice($._word_part, $.concatenation),

    concatenation: ($) =>
      seq($._word_part, repeat1(seq(sym('_concat'), choice($._word_part, alias($._hash_word, $.word))))),

    _word_part: ($) =>
      choice(
        $.word,
        $.glob_pattern,
        alias(sym('_glob_group'), $.glob_pattern),
        sym('zsh_glob_qualifier'),
        sym('zsh_glob_modifier'),
        sym('zsh_extended_glob_flags'),
        $.brace_expression,
        alias(sym('_word_brace_start'), $.word),
        alias(sym('_word_brace_end'), $.word),
        alias($._bracket, $.word),
        alias(sym('_literal_dollar'), $.word),
        $.process_substitution,
        $._quoted_or_expansion
      ),

    _quoted_or_expansion: ($) => choice($.string, $.raw_string, $.ansi_c_string, $._expansion),

    _expansion: ($) => choice($.variable_ref, $.expansion, $.command_substitution, $.arithmetic_expansion),

    // Literal braces at the start are a word of their own. Otherwise recovery from `{}{}{}` would read all the remaining
    // text again after each block.
    word: () =>
      token(
        choice(
          seq(
            choice(new RegExp(`[^#${WORD_BREAKS}]`), /\\[^\r\n]/),
            repeat(choice(PLAIN_CHARACTER, /\\[^\r\n]/, LITERAL_BRACES))
          ),
          LITERAL_BRACES
        )
      ),

    // A `#` starts a comment only at the start of a word.
    _hash_word: () => token(prec(1, seq('#', repeat(choice(PLAIN_CHARACTER, /\\[^\r\n]/, LITERAL_BRACES))))),

    // A bracket or brace that belongs to no pattern
    _bracket: () => token(prec(-1, choice('{', '}', '[', ']'))),

    glob_pattern: () =>
      token(
        seq(
          optional(
            seq(choice(new RegExp(`[^#${WORD_BREAKS}]`), /\\[^\r\n]/), repeat(choice(PLAIN_CHARACTER, /\\[^\r\n]/)))
          ),
          GLOB_OPERATOR,
          repeat(choice(PLAIN_CHARACTER, /\\[^\r\n]/, GLOB_OPERATOR))
        )
      ),

    brace_expression: ($) =>
      seq(
        alias(sym('_brace_range_start'), '{'),
        $._range_bound,
        token.nonkeyword(token.immediate('..')),
        $._range_bound,
        optional(seq(token.nonkeyword(token.immediate('..')), $._range_bound)),
        token.nonkeyword(token.immediate('}'))
      ),

    _range_bound: ($) => choice(alias($._range_number, $.number), alias($._range_letter, $.word)),

    _range_number: () => token.nonkeyword(token.immediate(/-?\d+/)),

    _range_letter: () => token.nonkeyword(token.immediate(/[A-Za-z]/)),

    string: ($) =>
      seq(
        alias(sym('_string_start'), '"'),
        repeat(choice($.string_content, alias(sym('_literal_dollar'), $.string_content), endedWord($._expansion))),
        alias(sym('_string_end'), '"')
      ),

    string_content: () => token.nonkeyword(prec(1, /([^"`$\\]|\\(.|\r?\n))+/)),

    raw_string: () => /'[^']*'/,

    ansi_c_string: () => /\$'([^'\\]|\\(.|\r?\n))*'/,

    _ended_operand: ($) => choice(seq($._operand, sym('_word_end')), sym('_word_end')),

    // Text with quotes and expansions up to a delimiter that depends on the construct: a pattern, a replacement, a
    // default value, or the key of an associative array.
    _operand: ($) => choice($._operand_part, alias($._operand_concatenation, $.concatenation)),

    _operand_concatenation: ($) => seq($._operand_part, repeat1(seq(sym('_concat'), $._operand_part))),

    _operand_part: ($) => choice(alias(sym('_text'), $.word), $._quoted_or_expansion),

    variable_ref: ($) =>
      prec.right(
        seq(
          alias(sym('_dollar'), '$'),
          optional(sym('expansion_style')),
          $._parameter,
          repeat($._subscript),
          optional(field('modifier', $.expansion_modifier))
        )
      ),

    _parameter: ($) =>
      choice(
        alias($._simple_parameter, sym('simple_variable_name')),
        alias($._special_parameter, sym('special_variable_name')),
        alias(sym('_hash_parameter'), sym('special_variable_name'))
      ),

    _simple_parameter: () => token.nonkeyword(token.immediate(/[A-Za-z_][A-Za-z0-9_]*/)),

    _special_parameter: () => token.nonkeyword(token.immediate(/[0-9]+|[*@?$!-]/)),

    _subscript: ($) =>
      choice(
        seq(
          sym('_subscript_start'),
          token.immediate('['),
          choice(
            field('index', sym('array_star')),
            field('index', sym('array_at')),
            seq($._subscript_index, repeat(seq(token.nonkeyword(','), $._subscript_index)))
          ),
          alias(sym('_subscript_end'), ']')
        ),
        seq(
          sym('_subscript_text_start'),
          token.immediate('['),
          field('index', $._ended_operand),
          alias(sym('_subscript_end'), ']')
        )
      ),

    _subscript_index: ($) =>
      choice(
        seq(
          optional(field('flags', alias(sym('_subscript_flags'), sym('zsh_array_subscript_flags')))),
          field('index', $._arithmetic)
        ),
        seq(
          field('flags', alias(sym('_subscript_pattern_flags'), sym('zsh_array_subscript_flags'))),
          field('index', $._ended_operand)
        )
      ),

    // `:h`, `:t2`, `:s/a/b/` and so on
    expansion_modifier: ($) =>
      prec.right(
        repeat1(
          choice(
            sym('_modifier'),
            seq(
              sym('_modifier_substitute_start'),
              field('search', $._ended_operand),
              optional(seq(sym('_substitute_separator'), field('replace', $._ended_operand))),
              sym('_modifier_substitute_end')
            )
          )
        )
      ),

    expansion: ($) =>
      seq(
        alias(sym('_expansion_start'), '${'),
        optional($._expansion_prefix),
        optional(
          choice(
            $._expansion_name,
            $.expansion_default,
            $.expansion_pattern,
            $.expansion_array,
            $.expansion_substring,
            $.expansion_with_modifier
          )
        ),
        alias(sym('_expansion_end'), '}')
      ),

    _expansion_prefix: ($) =>
      choice(
        seq(field('flags', $.expansion_flags), optional(field('style', sym('expansion_style')))),
        seq(field('style', sym('expansion_style')), optional(field('flags', $.expansion_flags)))
      ),

    expansion_flags: () => token.immediate(/\(([^()]|\(([^()]|\(([^()]|\([^()]*\))*\))*\))+\)/),

    _expansion_name: ($) =>
      seq(field('name', choice($._parameter, endedWord($._quoted_or_expansion))), repeat($._subscript)),

    expansion_default: ($) =>
      seq(
        optional($._expansion_name),
        field('operator', sym('default_operator')),
        optional(field('default', $.expansion_default_list))
      ),

    expansion_default_list: ($) => repeat1(endedWord($._operand)),

    expansion_pattern: ($) => seq(optional($._expansion_name), $._pattern_operation),

    _pattern_operation: ($) =>
      choice(
        seq(field('operator', sym('pattern_operator')), field('pattern', $._ended_operand)),
        seq(
          field('operator', sym('substitute_operator')),
          field('pattern', $._ended_operand),
          optional(seq(sym('_substitute_separator'), field('replacement', $._ended_operand)))
        )
      ),

    expansion_array: ($) =>
      seq($._expansion_name, field('operator', sym('array_operator')), endedWord(field('array', $._operand))),

    expansion_substring: ($) =>
      seq(
        $._expansion_name,
        alias(sym('_substring_operator'), ':'),
        field('offset', $._substring_number),
        optional(seq(alias(sym('_substring_operator'), ':'), field('length', $._substring_number))),
        optional(field('modifier', $.expansion_modifier))
      ),

    _substring_number: ($) => seq(optional($._arithmetic_expression), sym('_arithmetic_end')),

    expansion_with_modifier: ($) => seq(optional($._expansion_name), field('modifier', $.expansion_modifier)),

    command_substitution: ($) =>
      choice(
        seq(sym('_command_start'), '$(', optional($._statements), alias(sym('_command_end'), ')')),
        seq(alias(sym('_backquote_start'), '`'), optional($._statements), alias(sym('_backquote_end'), '`'))
      ),

    process_substitution: ($) => seq(sym('_process_start'), optional($._statements), alias(sym('_command_end'), ')')),

    arithmetic_expansion: ($) =>
      choice(
        seq(
          sym('_arithmetic_expansion_start'),
          '$((',
          optional($.arithmetic_base),
          optional($._arithmetic_list),
          alias(sym('_arithmetic_close'), '))')
        ),
        seq(alias(sym('_bracket_arithmetic_start'), '$['), $._arithmetic_list, alias(sym('_subscript_end'), ']'))
      ),

    arithmetic_base: ($) =>
      choice(
        token(/\[##?[0-9]*(_[0-9]*)?\]/),
        seq(alias(token.nonkeyword(/\[#{0,2}/), '['), endedWord($._expansion), ']')
      ),

    comment: () => token(prec(-10, /#[^\r\n]*/)),
  },
});

/**
 * The scanner ends each word with an empty token, so what may follow the word does not multiply the states inside it.
 *
 * @param {RuleOrLiteral} rule
 */
function endedWord(rule) {
  return seq(rule, sym('_word_end'));
}

/**
 * One token for operators of the same precedence, so that each does not need states of its own
 *
 * @param {[string, ...string[]]} literals
 */
function operators(...literals) {
  return alias(token.nonkeyword(literals.length > 1 ? choice(...literals) : literals[0]), sym('arithmetic_operator'));
}
