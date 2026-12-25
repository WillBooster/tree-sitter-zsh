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
/** @typedef {[operator: RuleOrLiteral, precedence: number, associativity?: 'left' | 'right'][]} OperatorTable */

const SPECIAL_CHARACTERS = [
  "'",
  '"',
  '<',
  '>',
  '{',
  '}',
  '[',
  ']',
  '(',
  ')',
  '`',
  '$',
  '|',
  '&',
  ';',
  '\\',
  ':',
  String.raw`\s`,
];

// Glob qualifier body, see zsh_glob_qualifier. Kept deliberately simple
// (an exact per-qualifier regex made `generate` run for over 30 minutes):
// anything but blanks, ( ) | ; &, with quoted sections and [..] read whole.
// The first character isn't ':' so that (:h) (:t:r) stay zsh_glob_modifier.
const GLOB_QUALIFIER_BODY =
  /([^()\s|;&'"\u005B\]:]|'[^']*'|"[^"]*"|\[[^\]\n]*\])([^()\s|;&'"\u005B\]]|'[^']*'|"[^"]*"|\[[^\]\n]*\])*/;

const PREC = {
  UPDATE: 0,
  ASSIGN: 1,
  TERNARY: 2,
  LOGICAL_OR: 3,
  LOGICAL_AND: 4,
  BITWISE_OR: 5,
  BITWISE_XOR: 6,
  BITWISE_AND: 7,
  EQUALITY: 8,
  COMPARE: 9,
  TEST: 10,
  UNARY: 11,
  SHIFT: 12,
  ADD: 13,
  MULTIPLY: 14,
  EXPONENT: 15,
  PREFIX: 17,
  POSTFIX: 18,
};

// Unlike C, Zsh binds shifts and bitwise operators tighter than `**`: `1 << 3 - 1` is 7.
const ARITHMETIC_PREC = {
  ...PREC,
  EQUALITY: 5,
  COMPARE: 6,
  ADD: 7,
  MULTIPLY: 8,
  EXPONENT: 9,
  BITWISE_OR: 10,
  BITWISE_XOR: 11,
  BITWISE_AND: 12,
  SHIFT: 13,
};

const OPERATOR_TABLES = {
  FULL: operatorTable('expression'),
  ARITHMETIC: operatorTable('arithmetic'),
};

// oxlint-disable-next-line unicorn/prefer-module -- Tree-sitter loads grammar.js as CommonJS.
module.exports = grammar({
  name: 'zsh',

  conflicts: ($) => [
    [$._condition],
    [$._expression, $.command_name],
    [$.command, $.variable_assignments],
    [$._short_function_body, $.command],
    [$._short_function_body, $.command, $.variable_assignments],
    [$.redirected_statement, $.command],
    [$._expression, $._regex_match_literal],
    [$._regex_match_literal, $._expansion_or_variable],
  ],

  inline: ($) => [
    $._statement,
    $._simple_statement,
    $._statement_or_comment,
    $._terminator,
    $._literal,
    $._terminated_statement,
    $._maybe_terminated_statement,
    $._primary_expression,
    $._simple_variable_name,
    $._special_variable_name,
    $._statement_not_subshell,
    $._statement_not_assignment,
    $._redirect,
    $._word_or_word_with_colon,
    $._function_name_piece,
  ],

  // Keep this list in the same order as enum TokenType in src/scanner.c.
  externals: () => [
    sym('heredoc_start'),
    sym('simple_heredoc_body'),
    sym('_heredoc_body_beginning'),
    sym('heredoc_content'),
    sym('heredoc_end'),
    sym('file_descriptor'),
    sym('_empty_value'),
    sym('_concat'),
    sym('_concat_regex'),
    sym('variable_name'),
    sym('simple_variable_name'),
    sym('special_variable_name'),
    sym('test_operator'),
    sym('regex'),
    sym('_regex_no_slash'),
    sym('_regex_no_space'),
    sym('_expansion_word'),
    sym('extglob_pattern'),
    sym('_raw_dollar'),
    sym('_bare_dollar'),
    sym('_peek_bare_dollar'),
    sym('_brace_start'),
    sym('_brace_expr_start'),
    sym('_immediate_double_hash'),
    sym('_array_star_token'),
    sym('_array_at_token'),
    '}', // CLOSING_BRACE
    ']', // CLOSING_BRACKET
    ')', // CLOSING_PAREN
    '))', // CLOSING_DOUBLE_PAREN
    '<<', // HEREDOC_ARROW
    '<<-', // HEREDOC_ARROW_DASH
    '<<<', // HERESTRING
    sym('_hash_pattern'),
    sym('_double_hash_pattern'),
    sym('_enter_pattern'),
    sym('_pattern_start'),
    sym('_pattern_suffix_start'),
    /\n/, // NEWLINE
    '(', // OPENING_PAREN
    '((', // DOUBLE_OPENING_PAREN
    '[',
    '[[',
    sym('escaped_open_paren'),
    sym('escaped_close_paren'),
    ']]',
    'esac',
    sym('_zsh_extended_glob_flags'),
    '"',
    "'",
    '`',
    sym('_subscript_flags'),
    sym('_subscript_pattern_flags'),
    sym('_subscript_pattern_word'),
    sym('_subscript_pattern_glob'),
    sym('_default_word'),
    sym('_test_pattern_word'),
    sym('_test_pattern_glob'),
    sym('_arithmetic_word'),
    sym('arithmetic_char_code'),
    sym('_literal_dollar'),
    sym('_subst_end'),
    sym('_function_name'),
    sym('_modifier_other'),
    sym('_brace_else'),
    sym('_brace_elif'),
    sym('_function_parens'),
    sym('_in_after_newline'),
    sym('_subscript_key'),
    sym('_ternary_colon'),
    sym('_private'),
    sym('__error_recovery'),
  ],

  extras: ($) => [$.comment, /\s/, /\\\r?\n/, /\\( |\t|\v|\f)/],

  supertypes: ($) => [$._expression],

  word: ($) => $._word,

  rules: {
    program: ($) => optional(choice($._statements, repeat1($._terminator))),

    _statements: ($) =>
      prec(
        1,
        seq(
          repeat($._terminator),
          repeat(seq($._statement_or_comment, optional($.comment), $._terminator)),
          $._statement_or_comment,
          optional($.comment),
          optional($._terminator)
        )
      ),

    zsh_glob_qualifier: () => seq('(', optional(token.immediate('#q')), token.immediate(GLOB_QUALIFIER_BODY), ')'),

    zsh_glob_modifier: () =>
      seq(
        '(',
        token.immediate(':'),
        token.immediate(/[threuoOnPAlUsSqQxXfFlW]/),
        optional(token.immediate(/[^)]*/)),
        ')'
      ),

    _terminated_statement: ($) => repeat1(seq($._statement, $._terminator)),

    _maybe_terminated_statement: ($) =>
      prec.right(
        choice(seq(repeat1(seq($._statement, $._terminator)), optional($._simple_statement)), $._simple_statement)
      ),

    _statement: ($) => choice($._statement_not_subshell, $.subshell),

    _statement_or_comment: ($) => choice($._statement_not_subshell, $.subshell, $.comment),

    _statement_not_subshell: ($) => choice($._statement_not_assignment, $.variable_assignment, $.variable_assignments),

    _statement_not_assignment: ($) =>
      choice(
        $.redirected_statement,
        $.command,
        $.declaration_command,
        $.unset_command,
        $.test_command,
        $.negated_command,
        $.timed_command,
        $.for_statement,
        $.foreach_statement,
        $.terse_for_statement,
        $.c_style_for_statement,
        $.while_statement,
        $.repeat_statement,
        $.select_statement,
        $.if_statement,
        $.case_statement,
        $.pipeline,
        $.coprocess_statement,
        $.list,
        $.compound_statement,
        $.function_definition
      ),

    _simple_statement: ($) =>
      choice(
        $.redirected_statement,
        $.variable_assignment,
        $.variable_assignments,
        $.command,
        $.declaration_command,
        $.unset_command,
        $.test_command,
        $.negated_command,
        $.timed_command,
        $.for_statement,
        $.foreach_statement,
        $.terse_for_statement,
        $.c_style_for_statement,
        $.while_statement,
        $.repeat_statement,
        $.select_statement,
        $.if_statement,
        $.pipeline,

        $.list,
        $.compound_statement,
        $.subshell,
        $.case_statement
      ),

    _statement_not_pipeline: ($) =>
      prec.right(
        -1,
        choice(
          $.redirected_statement,
          $.variable_assignment,
          $.variable_assignments,
          $.command,
          $.declaration_command,
          $.unset_command,
          $.test_command,
          $.negated_command,
          $.timed_command,
          $.for_statement,
          $.foreach_statement,
          $.terse_for_statement,
          $.c_style_for_statement,
          $.while_statement,
          $.repeat_statement,
          $.select_statement,
          $.if_statement,
          $.case_statement,
          $.compound_statement,
          $.function_definition,
          $.subshell
        )
      ),

    redirected_statement: ($) =>
      choice(
        prec.dynamic(
          -1,
          prec.right(
            -1,
            choice(
              seq(
                field('body', choice($._statement_not_assignment, $.subshell)),
                field('redirect', repeat1(choice($._redirect, $.heredoc_redirect)))
              ),
              seq(field('body', choice($.if_statement, $.while_statement)), $.herestring_redirect),
              field('redirect', repeat1($._redirect))
            )
          )
        ),
        // `a=b > c` can end here, where `command` would skip the newline and take the next line as its name
        prec.dynamic(
          2,
          prec.right(
            seq(
              field('body', choice($.variable_assignment, $.variable_assignments)),
              field('redirect', repeat1(choice($._redirect, $.heredoc_redirect)))
            )
          )
        )
      ),

    for_statement: ($) =>
      seq(
        'for',
        $._for_names,
        optional(seq(choice('in', alias(sym('_in_after_newline'), 'in')), repeat(field('value', $._literal)))),
        $._terminator,
        field('body', choice($.do_group, $.compound_statement, prec.right(-2, $._statement)))
      ),

    // First name may be a normal variable name or digits; later names use
    // _for_name so the scanner can't take the `in` keyword as a name.
    _for_names: ($) =>
      seq(
        field('variable', choice($._simple_variable_name, alias($._for_name, sym('simple_variable_name')))),
        repeat(field('variable', alias($._for_name, sym('simple_variable_name'))))
      ),

    _for_name: () => token(/[A-Za-z_][A-Za-z0-9_]*|[0-9]+/),

    foreach_statement: ($) =>
      seq(
        'foreach',
        repeat1(field('variable', $._simple_variable_name)),
        '(',
        repeat(field('value', $._literal)),
        ')',
        optional($._terminator),
        field('body', optional($._terminated_statement)),
        'end'
      ),

    terse_for_statement: ($) =>
      prec(
        2,
        seq(
          'for',
          $._for_names,
          '(',
          field('value', repeat1($._literal)),
          ')',
          field('body', choice($._statement, seq($._terminator, $.do_group)))
        )
      ),

    c_style_for_statement: ($) =>
      seq('for', '((', $._for_body, '))', optional(';'), field('body', choice($.do_group, $.compound_statement))),
    _for_body: ($) =>
      seq(
        field('initializer', commaSep($._arithmetic_expression)),
        $._terminator,
        field('condition', commaSep($._arithmetic_expression)),
        $._terminator,
        field('update', commaSep($._arithmetic_expression))
      ),

    while_statement: ($) =>
      seq(
        choice('while', 'until'),
        choice(
          seq(field('condition', $._condition), field('body', choice($.do_group, $.compound_statement))),
          seq(field('condition', $._short_condition), field('body', $._short_body))
        )
      ),

    repeat_statement: ($) =>
      seq(
        'repeat',
        field(
          'count',
          choice($.number, $.word, $._simple_variable_name, $.variable_ref, $.expansion, $.arithmetic_expansion)
        ),
        choice(seq($._terminator, field('body', $.do_group)), $.compound_statement, prec.right(-2, $._statement))
      ),

    select_statement: ($) =>
      seq(
        'select',
        field('variable', $._simple_variable_name),
        optional(seq('in', repeat1($._literal))),
        $._terminator,
        field('body', $.do_group)
      ),

    do_group: ($) => seq('do', optional(';'), optional($._terminated_statement), 'done'),

    _condition: ($) =>
      choice(
        $._terminated_statement,
        seq(
          optional($._terminated_statement),
          choice(
            $.test_command,
            $.compound_statement,
            alias(choice($._negated_short_condition, $._negated_closed_statement), $.negated_command),
            $.list
          )
        )
      ),

    if_statement: ($) =>
      choice(
        seq(
          'if',
          field('condition', $._condition),
          'then',
          optional(';'),
          optional($._terminated_statement),
          repeat($.elif_clause),
          optional($.else_clause),
          'fi'
        ),

        prec.right(seq('if', field('condition', $._short_condition), field('body', $._short_body)))
      ),

    _short_condition: ($) =>
      // A redirect belongs to the condition: `if [[ a ]] 2> b; then c; fi`
      prec(-2, choice($.test_command, $.compound_statement, alias($._negated_short_condition, $.negated_command))),
    // `{ ... }` ends the statement, while a command without braces takes the operators after it: `&& c` belongs to the
    // loop in `while (( a )) { b } && c` but to the body in `while (( a )) b && c`.
    _short_body: ($) =>
      choice(
        prec(1, $.compound_statement),
        prec(
          -3,
          choice(
            $.command,
            $.redirected_statement,
            $.variable_assignment,
            $.variable_assignments,
            $.declaration_command,
            $.unset_command,
            $.test_command,
            $.negated_command,
            $._control_statement,
            $.if_statement,
            $.subshell,
            $.list,
            $.pipeline
          )
        )
      ),
    _negated_short_condition: ($) => prec(-1, seq('!', choice($.test_command, $.compound_statement, $.subshell))),

    _negated_closed_statement: ($) => seq('!', choice($.variable_assignment, $.case_statement, $.function_definition)),

    elif_clause: ($) => seq('elif', $._condition, 'then', optional(';'), optional($._terminated_statement)),

    else_clause: ($) => seq('else', optional(';'), optional($._terminated_statement)),

    case_statement: ($) =>
      seq(
        'case',
        field('value', $._case_value),
        optional($._terminator),
        optional($.comment),
        'in',
        optional($._terminator),
        optional(seq(repeat($.case_item), alias($.last_case_item, $.case_item))),
        'esac'
      ),

    _case_value: ($) => $._literal,

    case_item: ($) => seq($._case_arm, $._case_termination),

    last_case_item: ($) => seq($._case_arm, optional($._case_termination)),

    _case_arm: ($) =>
      seq(
        optional('('),
        field('value', $._case_pattern),
        repeat(seq('|', field('value', $._case_pattern))),
        ')',
        optional($._case_item_statements)
      ),

    _case_pattern: ($) => choice($._literal, $._extglob_blob),

    _case_termination: () =>
      prec(
        1,
        choice(
          field('termination', choice(';;', alias(/&[|!]?[ \t]*;;/, ';;'))),
          field(
            'fallthrough',
            choice(
              alias(';&', sym('case_fallthrough')),
              alias(';;&', sym('case_test_next')),
              alias(';|', sym('case_test_next')),
              alias(/&[|!]?[ \t]*;&/, sym('case_fallthrough')),
              alias(/&[|!]?[ \t]*;\|/, sym('case_test_next'))
            )
          )
        )
      ),

    function_definition: ($) =>
      prec(
        4,
        prec.right(
          choice(
            seq(
              '(',
              ')',
              field('body', $._function_body),
              repeat(field('argument', $._literal)),
              optional(field('redirect', $._redirect))
            ),
            seq(
              'function',
              repeat(
                field(
                  'name',
                  choice(
                    $._word_or_word_with_colon,
                    alias(sym('_function_name'), $.word),
                    $.variable_ref,
                    $.expansion,
                    $.glob_pattern,
                    alias($._function_concatenated_name, $.concatenation)
                  )
                )
              ),
              choice(
                seq(field('body', $._function_body), field('redirect', optional($._redirect))),
                $._parenthesized_function_rest
              )
            ),
            seq(
              field(
                'name',
                choice(
                  $._word_or_word_with_colon,
                  alias(sym('_function_name'), $.word),
                  $._expansion_or_variable,
                  $.concatenation
                )
              ),
              $._parenthesized_function_rest
            )
          )
        )
      ),

    _function_body: ($) => choice($.compound_statement, $.subshell, $.test_command, $.if_statement),

    // A command can be the body only after `()`: words that follow `function a` directly are further names
    _parenthesized_function_rest: ($) =>
      prec.right(
        4,
        seq(
          alias(sym('_function_parens'), '()'),
          choice(
            seq(field('body', $._function_body), field('redirect', optional($._redirect))),
            field('body', choice($._short_function_body, alias($._redirected_function_body, $.redirected_statement)))
          )
        )
      ),

    _short_function_body: ($) =>
      choice(
        $.function_definition,
        $._control_statement,
        $.command,
        $.variable_assignment,
        $.variable_assignments,
        $.declaration_command,
        $.unset_command
      ),

    // Recursion instead of `repeat1`, whose steps would lose the precedence over the end of the function
    _redirected_function_body: ($) =>
      prec.left(
        5,
        seq(
          choice(field('body', $._short_function_body), $._redirected_function_body),
          field('redirect', choice($._redirect, $.heredoc_redirect))
        )
      ),

    _control_statement: ($) =>
      choice(
        $.for_statement,
        $.foreach_statement,
        $.terse_for_statement,
        $.c_style_for_statement,
        $.while_statement,
        $.repeat_statement,
        $.select_statement,
        $.case_statement
      ),

    _function_concatenated_name: ($) =>
      seq($._function_name_piece, repeat1(seq(sym('_concat'), $._function_name_piece))),

    _function_name_piece: ($) =>
      choice($.word, $.string, $._expansion_or_variable, alias($._special_character, $.word)),

    compound_statement_no_always: ($) =>
      prec(
        2,
        seq(
          alias(sym('_brace_start'), '{'),
          optional($._maybe_terminated_statement),

          '}'
        )
      ),

    compound_statement: ($) =>
      seq(
        alias(sym('_brace_start'), '{'),
        optional($._maybe_terminated_statement),

        $._block_close,
        optional($.always_clause)
      ),

    _block_close: ($) =>
      choice(
        '}',
        seq(alias(sym('_brace_else'), '} else'), alias($._else_block, $.else_clause)),
        seq(alias(sym('_brace_elif'), '} elif'), alias($._elif_block, $.elif_clause))
      ),
    _else_block: ($) => seq(alias(sym('_brace_start'), '{'), optional($._maybe_terminated_statement), $._block_close),
    _elif_block: ($) =>
      seq(
        field('condition', $._short_condition),
        alias(sym('_brace_start'), '{'),
        optional($._maybe_terminated_statement),
        $._block_close
      ),

    always_clause: ($) => seq('always', field('always', choice($.compound_statement_no_always, $.command, $.pipeline))),

    coprocess_statement: ($) => prec(2, seq('coproc', optional(field('name', $.word)), field('command', $.command))),

    subshell: ($) => seq('(', $._statements, ')'),

    pipeline: ($) => prec.right(seq($._statement_not_pipeline, $._pipeline_tail)),

    _pipeline_tail: ($) => prec.left(seq(optional($._pipeline_tail), choice('|', '|&'), $._statement_not_pipeline)),

    list: ($) => prec.left(-2, seq($._statement, choice('&&', '||'), $._statement)),

    negated_command: ($) =>
      seq(
        '!',
        choice(
          prec(2, $.command),
          prec(1, $.variable_assignment),
          $.test_command,
          $.subshell,
          $.compound_statement,
          $.declaration_command,
          $.unset_command,
          $.function_definition,
          $.if_statement,
          $._control_statement
        )
      ),

    timed_command: ($) => prec.right(-1, seq('time', optional(choice($._statement_not_pipeline, $.pipeline)))),

    test_command: ($) =>
      prec(
        2,
        choice(
          seq('[', optional(choice($._expression, $.redirected_statement)), ']'),
          seq('[[', $._test_condition, ']]'),
          seq('((', optional($.arithmetic_base), commaSep($._arithmetic_expression), '))')
        )
      ),

    _test_condition: ($) =>
      choice(
        alias($._test_or, $.binary_expression),
        alias($._test_and, $.binary_expression),
        alias($._test_not, $.unary_expression),
        alias($._test_group, $.parenthesized_expression),
        alias($._test_unary, $.unary_expression),
        alias($._test_command_binary_expression, $.binary_expression),
        $._literal
      ),

    _test_or: ($) =>
      prec.left(1, seq(field('left', $._test_condition), field('operator', '||'), field('right', $._test_condition))),

    _test_and: ($) =>
      prec.left(2, seq(field('left', $._test_condition), field('operator', '&&'), field('right', $._test_condition))),

    _test_not: ($) => prec.right(3, seq(field('operator', '!'), $._test_condition)),

    _test_group: ($) => seq('(', $._test_condition, ')'),

    _test_unary: ($) =>
      choice(
        prec(4, seq(field('operator', sym('test_operator')), $._literal)),

        prec(
          4,
          seq(field('operator', sym('test_operator')), field('count', $.number), choice($._literal, $._test_pattern))
        )
      ),

    _test_command_binary_expression: ($) =>
      prec(
        5,
        choice(
          seq(field('left', $._literal), field('operator', '=~'), field('right', $._regex_match_expression)),

          seq(
            field('left', $._literal),
            field('operator', choice('=', '==', '!=')),
            field('right', choice($._literal, $._test_pattern))
          ),
          seq(
            field('left', $._literal),
            field('operator', choice(sym('test_operator'), '<', '>')),
            field('right', choice($._literal, alias($._test_arithmetic, $.arithmetic_expansion)))
          )
        )
      ),

    // [[ $a -gt ((b + 2)) ]]: numeric operands are arithmetic
    _test_arithmetic: ($) => seq('((', $._arithmetic_expression, '))'),

    _test_pattern: ($) =>
      choice(
        $._test_pattern_piece,
        alias($._test_pattern_concatenation, $.concatenation),
        alias($._test_glob_flagged, $.glob_pattern),
        alias($._test_glob_qualified, $.glob_pattern)
      ),

    _test_glob_flagged: ($) =>
      seq(
        field('flags', $.zsh_extended_glob_flags),
        repeat(field('flags', $.zsh_extended_glob_flags)),
        choice(
          sym('_test_pattern_word'),
          sym('_test_pattern_glob'),
          alias($._test_pattern_concatenation, $.concatenation)
        ),
        optional(field('qualifier', $.zsh_glob_qualifier))
      ),

    _test_glob_qualified: ($) =>
      seq(choice(sym('_test_pattern_word'), sym('_test_pattern_glob')), field('qualifier', $.zsh_glob_qualifier)),

    _test_pattern_concatenation: ($) =>
      prec.left(
        choice(
          seq($._test_pattern_piece, repeat1($._test_pattern_element)),
          seq(
            repeat1($._test_pattern_nonpiece),
            choice($._test_pattern_piece, $.zsh_extended_glob_flags),
            repeat($._test_pattern_element)
          )
        )
      ),

    _test_pattern_element: ($) => choice($._test_pattern_piece, $.zsh_extended_glob_flags, $._test_pattern_nonpiece),

    _test_pattern_nonpiece: ($) =>
      choice($.variable_ref, $.expansion, $.command_substitution, $.string, $.raw_string, $.ansi_c_string),

    _test_pattern_piece: ($) =>
      choice(alias(sym('_test_pattern_word'), $.word), alias(sym('_test_pattern_glob'), $.glob_pattern)),

    declaration_command: ($) =>
      prec.left(
        seq(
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
          repeat(choice($.variable_assignment, field('argument', $._literal), field('redirect', $._redirect)))
        )
      ),

    unset_command: ($) =>
      prec.left(seq(choice('unset', 'unsetenv'), repeat(choice($._literal, $._simple_variable_name)))),

    command: ($) =>
      prec.left(
        seq(
          prec(4, repeat(choice($.variable_assignment, field('redirect', $._redirect)))),
          field('name', $.command_name),
          prec(
            4,
            repeat(
              choice(
                field('argument', $._literal),

                field('argument', seq(choice('=~', '=='), choice($._literal, sym('regex'))))
              )
            )
          )
        )
      ),

    command_name: ($) => $._literal,

    variable_assignment: ($) =>
      seq(
        field('name', choice(sym('variable_name'), $.subscript)),
        choice('=', '+='),
        field('value', choice($._literal, $.array, sym('_empty_value'), alias($._comment_word, $.word)))
      ),

    variable_assignments: ($) =>
      prec.dynamic(1, prec.right(seq($.variable_assignment, repeat1($.variable_assignment)))),

    subscript: ($) => prec.left(seq(field('name', sym('variable_name')), '[', $._subscript_body_with_string, ']')),

    _param_arithmetic_expression: ($) =>
      prec(
        1,
        choice(
          $._param_arithmetic_literal,
          $.concatenation,
          alias($._param_arithmetic_unary_expression, $.unary_expression),
          alias($._param_arithmetic_ternary_expression, $.ternary_expression),
          alias($._param_arithmetic_binary_expression, $.binary_expression),
          alias($._param_arithmetic_postfix_expression, $.postfix_expression),
          alias($._param_arithmetic_parenthesized_expression, $.parenthesized_expression),
          $.command_substitution,
          $.process_substitution,
          $.arithmetic_expansion,
          $.brace_expression
        )
      ),

    _param_arithmetic_literal: ($) =>
      prec(
        1,
        choice(
          $.number,

          alias($._param_subscript, $.subscript),
          $.variable_ref,
          $.expansion,
          sym('variable_name'),
          $.string,
          $.glob_pattern,
          $._word_or_word_with_colon
        )
      ),

    _param_subscript: ($) => prec.left(seq(field('name', sym('variable_name')), '[', $._subscript_body, ']')),

    _param_arithmetic_binary_expression: ($) =>
      createBinaryExpression(OPERATOR_TABLES.ARITHMETIC, $._param_arithmetic_expression),

    _param_arithmetic_ternary_expression: ($) =>
      prec.right(
        PREC.TERNARY,
        seq(
          field('condition', $._param_arithmetic_expression),
          '?',
          field('consequence', $._param_arithmetic_expression),
          ':',
          field('alternative', $._param_arithmetic_expression)
        )
      ),

    _param_arithmetic_unary_expression: ($) =>
      choice(
        prec(PREC.PREFIX, seq(field('operator', tokenLiterals(1, '++', '--')), $._param_arithmetic_expression)),
        prec(PREC.PREFIX, seq(field('operator', tokenLiterals(1, '-', '+', '~')), $._param_arithmetic_expression)),
        prec.right(PREC.PREFIX, seq(field('operator', '!'), $._param_arithmetic_expression))
      ),

    _param_arithmetic_postfix_expression: ($) =>
      prec(PREC.POSTFIX, seq($._param_arithmetic_expression, field('operator', arithmeticOperators('++', '--')))),

    _param_arithmetic_parenthesized_expression: ($) => seq('(', $._param_arithmetic_expression, ')'),

    array_star: () => sym('_array_star_token'),
    array_at: () => sym('_array_at_token'),

    _subscript_body: ($) =>
      choice(
        seq(
          optional(field('flags', alias(sym('_subscript_flags'), sym('zsh_array_subscript_flags')))),
          field(
            'index',
            choice($._param_arithmetic_expression, $.array_star, $.array_at, alias(sym('_subscript_key'), $.word))
          )
        ),
        seq(
          field('flags', alias(sym('_subscript_pattern_flags'), sym('zsh_array_subscript_flags'))),

          optional(field('index', $._subscript_pattern))
        )
      ),

    _subscript_body_with_string: ($) =>
      choice(
        seq(
          optional(field('flags', alias(sym('_subscript_flags'), sym('zsh_array_subscript_flags')))),

          field(
            'index',
            choice(
              $._param_arithmetic_expression,
              $.array_star,
              $.array_at,
              alias(sym('_subscript_key'), $.word),
              $.string,
              $.raw_string
            )
          )
        ),
        seq(
          field('flags', alias(sym('_subscript_pattern_flags'), sym('zsh_array_subscript_flags'))),

          optional(field('index', $._subscript_pattern))
        )
      ),

    _subscript_pattern: ($) =>
      choice($._subscript_pattern_piece, alias($._subscript_pattern_concatenation, $.concatenation)),

    _subscript_pattern_concatenation: ($) =>
      prec.left(seq($._subscript_pattern_piece, repeat1($._subscript_pattern_piece))),

    _subscript_pattern_piece: ($) =>
      choice(
        alias(sym('_subscript_pattern_word'), $.word),
        alias(sym('_subscript_pattern_glob'), $.glob_pattern),
        $.variable_ref,
        $.expansion,
        $.command_substitution,
        $.string,
        $.raw_string
      ),

    file_redirect: ($) =>
      prec.left(
        seq(
          field('descriptor', optional(sym('file_descriptor'))),
          choice(
            seq(
              choice(
                '<',
                '>',
                '>>',
                '&>',
                '&>>',
                '<&',
                '>&',
                '>|',
                '<>',
                '>!',
                '>>|',
                '>>!',
                '&>|',
                '&>!',
                '&>>|',
                '&>>!'
              ),
              field('destination', $._destinations)
            ),
            seq(choice('<&-', '>&-'), optional(field('destination', $._literal)))
          )
        )
      ),

    // `a=b > c d`: `d` is preferably a command, not another destination
    _destinations: ($) => prec.left(choice($._literal, prec.dynamic(-4, seq($._destinations, $._literal)))),

    _named_fd_redirect: ($) =>
      prec.left(
        seq(
          field('descriptor', alias($._named_fd_with_operator, sym('file_descriptor'))),
          optional(field('destination', repeat1($._literal)))
        )
      ),
    _named_fd_with_operator: () =>
      token(
        seq(
          /\{[A-Za-z_][A-Za-z0-9_]*\}/,
          choice('<>', '>>|', '>>!', '>>', '>|', '>!', '<&-', '>&-', '<&', '>&', '<', '>')
        )
      ),

    heredoc_redirect: ($) =>
      seq(
        field('descriptor', optional(sym('file_descriptor'))),
        choice('<<', '<<-'),
        sym('heredoc_start'),
        optional(
          choice(
            alias($._heredoc_pipeline, $.pipeline),
            seq(field('redirect', repeat1($._redirect)), optional($._heredoc_expression)),
            $._heredoc_expression,
            $._heredoc_command
          )
        ),
        /\n/,
        choice($._heredoc_body, $._simple_heredoc_body)
      ),

    _heredoc_pipeline: ($) => seq(choice('|', '|&'), $._statement),

    _heredoc_expression: ($) => seq(field('operator', choice('||', '&&')), field('right', $._statement)),

    _heredoc_command: ($) => repeat1(field('argument', $._literal)),

    _heredoc_body: ($) => seq($.heredoc_body, sym('heredoc_end')),

    heredoc_body: ($) =>
      seq(
        sym('_heredoc_body_beginning'),
        repeat(choice($.expansion, $.variable_ref, $.command_substitution, sym('heredoc_content')))
      ),

    _simple_heredoc_body: ($) => seq(alias(sym('simple_heredoc_body'), $.heredoc_body), sym('heredoc_end')),

    herestring_redirect: ($) =>
      prec.left(1, seq(optional(field('descriptor', sym('file_descriptor'))), '<<<', $._literal)),

    _redirect: ($) => choice($.file_redirect, alias($._named_fd_redirect, $.file_redirect), $.herestring_redirect),

    _expression: ($) =>
      choice(
        $._literal,
        $.unary_expression,
        $.ternary_expression,
        $.binary_expression,
        $.postfix_expression,
        $.parenthesized_expression
      ),

    binary_expression: ($) =>
      createBinaryExpression([...OPERATOR_TABLES.FULL, [sym('test_operator'), PREC.TEST]], $._expression, [
        prec(
          PREC.ASSIGN,
          seq(field('left', $._expression), field('operator', '=~'), field('right', $._regex_match_expression))
        ),

        prec(
          PREC.EQUALITY,
          seq(field('left', $._expression), field('operator', choice('==', '!=')), field('right', $._extglob_blob))
        ),
      ]),

    ternary_expression: ($) =>
      prec.left(
        PREC.TERNARY,
        seq(
          field('condition', $._expression),
          '?',
          field('consequence', $._expression),
          ':',
          field('alternative', $._expression)
        )
      ),

    unary_expression: ($) =>
      choice(
        prec(PREC.PREFIX, seq(field('operator', tokenLiterals(1, '++', '--')), $._expression)),
        prec(PREC.UNARY, seq(field('operator', tokenLiterals(1, '-', '+', '~')), $._expression)),
        prec.right(PREC.UNARY, seq(field('operator', '!'), $._expression)),
        prec.right(PREC.TEST, seq(field('operator', sym('test_operator')), $._expression))
      ),

    postfix_expression: ($) =>
      prec(PREC.POSTFIX, seq($._expression, field('operator', arithmeticOperators('++', '--')))),

    parenthesized_expression: ($) => seq('(', $._expression, ')'),

    _regex_match_expression: ($) =>
      choice($._regex_match_literal, alias($._regex_match_concatenation, $.concatenation)),

    _regex_match_literal: ($) =>
      choice(
        alias(sym('_regex_no_space'), sym('regex')),
        alias(sym('_literal_dollar'), sym('regex')),
        $.word,
        $.string,
        $.raw_string,
        $.ansi_c_string,
        $.expansion,
        $.variable_ref,
        $.command_substitution,
        $.arithmetic_expansion
      ),

    _regex_match_concatenation: ($) =>
      prec(
        -1,
        seq(
          $._regex_match_literal,
          repeat1(seq(choice(sym('_concat_regex'), alias(/`\s*`/, '``')), $._regex_match_literal))
        )
      ),

    _literal: ($) =>
      choice($._primary_expression, $.concatenation, alias(prec(-2, repeat1($._special_character)), $.word)),

    _primary_expression: ($) =>
      choice(
        $.qualified_expression,
        $._expansion_or_variable,
        $.glob_pattern,
        $._word_or_word_with_colon,
        alias(sym('test_operator'), $.word),
        alias(sym('escaped_open_paren'), $.word),
        alias(sym('escaped_close_paren'), $.word),
        $.string,
        $.raw_string,
        $.translated_string,
        $.ansi_c_string,
        $.number,
        $.command_substitution,
        $.process_substitution,
        $.arithmetic_expansion,
        $.brace_expression,

        alias(sym('_literal_dollar'), $.word)
      ),

    _limited_primary_expression: ($) =>
      choice(
        $.expansion,
        $.variable_ref,
        $.string,
        $.raw_string,
        $.translated_string,
        $.ansi_c_string,
        $.number,
        $.command_substitution,
        $.process_substitution,
        $.arithmetic_expansion
      ),

    _expansion_or_variable: ($) => choice($.expansion, $.variable_ref),

    arithmetic_expansion: ($) =>
      prec(
        4,
        choice(
          seq(
            alias(seq(sym('_bare_dollar'), '(('), '$(('),
            optional($.arithmetic_base),
            commaSep1($._arithmetic_expression),
            '))'
          ),
          seq(alias(seq(sym('_bare_dollar'), '['), '$['), $._arithmetic_expression, ']')
        )
      ),

    brace_expression: ($) =>
      seq(
        alias(sym('_brace_expr_start'), '{'),
        alias(token.nonkeyword(token.immediate(/-?\d+/)), $.number),
        token.nonkeyword(token.immediate('..')),
        alias(token.nonkeyword(token.immediate(/-?\d+/)), $.number),
        optional(
          seq(token.nonkeyword(token.immediate('..')), alias(token.nonkeyword(token.immediate(/-?\d+/)), $.number))
        ),
        '}'
      ),

    _glob_innards: () =>
      token(
        choice(
          seq(
            choice(
              /\*\*/,
              /\*/,
              /\?/,
              /\[[!^]?(\\.|[^\]\\\n])*\]/,
              /<[0-9]*-[0-9]*>/,
              /\{[^}]*,[^}]*\}/,
              /\([^)|]*(\|[^)|]*)+\)/
            ),
            repeat(
              choice(
                /[^\s'"*?\u005B{()}<=\];\\]/,
                /\\./,
                /\*\*/,
                /\*/,
                /\?/,
                /\[[!^]?(\\.|[^\]\\\n])*\]/,
                /<[0-9]*-[0-9]*>/,
                /\{[^}]+,[^}]*\}/,
                /~/,
                /\([^)|]*(\|[^)|]*)+\)/
              )
            )
          ),

          seq(
            repeat1(choice(/[^\s'"*?\u005B{()}<=\];#\\]/, /\\./)),
            choice(
              /\*\*/,
              /\*/,
              /\?/,
              /\[[!^]?(\\.|[^\]\\\n])*\]/,
              /<[0-9]*-[0-9]*>/,
              /\{[^}]*,[^}]*\}/,
              /\([^)|]*(\|[^)|]*)+\)/
            ),
            repeat(
              choice(
                /[^\s'"*?\u005B{()}<=\];\\]/,
                /\\./,
                /\*\*/,
                /\*/,
                /\?/,
                /\[[!^]?(\\.|[^\]\\\n])*\]/,
                /<[0-9]*-[0-9]*>/,
                /\{[^}]+,[^}]*\}/,
                /~/,
                /\([^)|]*(\|[^)|]*)+\)/
              )
            )
          )
        )
      ),

    qualified_expression: ($) =>
      prec(
        2,
        seq(
          field('expression', choice($.expansion, $.command_substitution, $.variable_ref, $.string)),
          field('qualifier', $.zsh_glob_qualifier)
        )
      ),

    _glob_suffix: ($) =>
      prec.right(
        choice(
          seq(field('qualifier', $.zsh_glob_qualifier), optional(field('modifier', $.zsh_glob_modifier))),
          field('modifier', $.zsh_glob_modifier)
        )
      ),

    glob_pattern: ($) =>
      prec.dynamic(
        -1,
        prec.right(
          choice(
            seq(
              optional(field('flags', $.zsh_extended_glob_flags)),
              field('pattern', $._glob_innards),

              repeat(seq(field('flags', $.zsh_extended_glob_flags), field('pattern', choice($._glob_innards, $.word)))),
              optional($._glob_suffix)
            ),

            seq(field('flags', $.zsh_extended_glob_flags), field('pattern', choice($.variable_ref, $.expansion))),

            prec(1, seq(optional(field('flags', $.zsh_extended_glob_flags)), field('pattern', $.word), $._glob_suffix))
          )
        )
      ),

    zsh_extended_glob_flags: () => sym('_zsh_extended_glob_flags'),

    _arithmetic_expression: ($) =>
      prec(
        1,
        choice(
          $._arithmetic_literal,
          alias($._arithmetic_unary_expression, $.unary_expression),
          alias($._arithmetic_ternary_expression, $.ternary_expression),
          alias($._arithmetic_binary_expression, $.binary_expression),
          alias($._arithmetic_postfix_expression, $.postfix_expression),
          alias($._arithmetic_parenthesized_expression, $.parenthesized_expression),
          $.arithmetic_call,
          $.command_substitution
        )
      ),

    _arithmetic_literal: ($) =>
      prec(
        1,
        choice(
          alias($._arithmetic_concatenation, $.concatenation),
          alias(sym('_arithmetic_word'), $.word),
          alias($._arithmetic_subscript, $.subscript),
          alias($._arithmetic_number, $.number),
          alias($._arithmetic_expanded_number, $.number),
          alias(token.nonkeyword('?'), $.word),
          sym('arithmetic_char_code'),
          $.arithmetic_expansion,
          $.variable_ref,
          $.expansion,
          $.string
        )
      ),

    _arithmetic_binary_expression: ($) => createBinaryExpression(OPERATOR_TABLES.ARITHMETIC, $._arithmetic_expression),

    _arithmetic_ternary_expression: ($) =>
      prec.right(
        PREC.TERNARY,
        seq(
          field('condition', $._arithmetic_expression),
          token.nonkeyword('?'),
          field('consequence', $._arithmetic_expression),
          alias(sym('_ternary_colon'), ':'),
          field('alternative', $._arithmetic_expression)
        )
      ),

    _arithmetic_unary_expression: ($) =>
      prec(
        PREC.PREFIX,
        seq(field('operator', arithmeticOperators('++', '--', '-', '+', '~', '!')), $._arithmetic_expression)
      ),

    _arithmetic_postfix_expression: ($) =>
      prec(PREC.POSTFIX, seq($._arithmetic_expression, field('operator', arithmeticOperators('++', '--')))),

    _arithmetic_parenthesized_expression: ($) => seq('(', commaSep1($._arithmetic_expression), ')'),

    _arithmetic_concatenation: ($) =>
      prec.left(seq($._arithmetic_piece, repeat1(seq(sym('_concat'), $._arithmetic_piece)))),
    _arithmetic_piece: ($) =>
      choice(
        sym('arithmetic_char_code'),
        alias(sym('_arithmetic_word'), $.word),
        alias($._arithmetic_number, $.number),
        $.variable_ref,
        $.expansion,
        $.command_substitution,
        $.arithmetic_expansion,
        $.string
      ),

    _arithmetic_subscript: ($) =>
      prec.left(
        seq(
          field('name', choice(alias(sym('_arithmetic_word'), sym('variable_name')), sym('arithmetic_char_code'))),
          '[',
          $._subscript_body_with_string,
          ']'
        )
      ),

    // 10#$month: an expansion supplies the digits
    _arithmetic_expanded_number: ($) =>
      seq(token.nonkeyword(prec(1, /[0-9]+#/)), choice($.variable_ref, $.expansion, $.command_substitution)),

    _arithmetic_number: () =>
      token.nonkeyword(
        prec(
          1,

          /0[xX][0-9A-Fa-f]+|[0-9]+#[0-9A-Za-z@_]+|([0-9]+\.?[0-9]*|\.[0-9]*)([eE][-+]?[0-9]+)?/
        )
      ),

    arithmetic_base: () => token(/\[##?[0-9]+(_[0-9]*)?\]/),

    arithmetic_call: ($) =>
      prec(
        2,
        seq(
          field('name', alias(sym('_arithmetic_word'), $.word)),
          '(',
          optional(
            seq(
              field('argument', $._arithmetic_expression),
              repeat(seq(token.nonkeyword(','), field('argument', $._arithmetic_expression)))
            )
          ),
          ')'
        )
      ),

    concatenation: ($) =>
      prec(
        -1,
        seq(
          choice($._primary_expression, alias($._special_character, $.word)),
          repeat1(
            seq(
              choice(sym('_concat'), alias(/`\s*`/, '``')),
              choice(
                $._primary_expression,
                alias($._special_character, $.word),
                alias($._comment_word, $.word),

                sym('_peek_bare_dollar')
              )
            )
          ),

          optional(seq(sym('_concat'), sym('_peek_bare_dollar')))
        )
      ),

    _special_character: () =>
      token(
        prec(
          -1,
          choice(
            token.immediate('{'),
            token.immediate('}'),
            token.immediate('['),
            token.immediate(']'),
            token.immediate(':')
          )
        )
      ),

    string: ($) =>
      seq(
        '"',
        repeat(
          seq(
            choice(
              $.string_content,
              alias(sym('_literal_dollar'), $.string_content),

              seq(sym('_bare_dollar'), alias($._string_content_after_dollar, $.string_content)),
              $.expansion,
              $.variable_ref,
              $.command_substitution,

              $.arithmetic_expansion
            ),
            optional(sym('_concat'))
          )
        ),
        optional(sym('_raw_dollar')),
        '"'
      ),

    _string_content_after_dollar: () => token(/([^"`$\\^=~+A-Za-z0-9_]|\\(.|\r?\n))([^"`$\\]|\\(.|\r?\n))*/),

    string_content: () => token(/([^"`$\\]|\\(.|\r?\n))+/),

    translated_string: ($) => prec(1, seq(sym('_bare_dollar'), $.string)),

    array: ($) => seq('(', repeat($._literal), ')'),

    raw_string: () => seq("'", /[^']*/, "'"),

    ansi_c_string: () => prec(0, seq(alias(sym('_bare_dollar'), '$'), "'", /([^'\\]|\\(.|\r?\n))*/, "'")),

    number: ($) =>
      choice(
        /-?(0x)?[0-9]+(#[0-9A-Za-z@_]+)?/,

        seq(/-?(0x)?[0-9]+#/, choice($.expansion, $.command_substitution))
      ),

    variable_ref: ($) => prec.right(1, seq(alias(sym('_bare_dollar'), '$'), $._variable_ref)),

    _variable_ref: ($) =>
      prec.right(
        40,
        seq(
          seq(optional($.expansion_style), choice($._special_variable_name, $._simple_variable_name)),
          optional(seq('[', $._subscript_body, ']')),
          optional(field('modifier', $.expansion_modifier))
        )
      ),

    dollar_variable: ($) =>
      prec.right(
        1,
        seq(
          alias(sym('_bare_dollar'), '$'),
          optional($.expansion_style),
          choice($._simple_variable_name, $._special_variable_name),

          optional(seq('[', $._subscript_body, ']'))
        )
      ),

    _expansion_variable_ref: ($) =>
      seq(
        choice(
          $._simple_variable_name,
          $._special_variable_name,
          $._raw_command_expansion,
          $._limited_primary_expression
        ),

        repeat(seq('[', $._subscript_body, ']'))
      ),

    expansion_substring: ($) => $._expansion_max_length,

    expansion_default_list: ($) => repeat1(choice($._literal, alias(sym('_default_word'), $.word))),

    _expansion_default_value: ($) => choice($.expansion_default_list, sym('_empty_value')),

    expansion_default: ($) =>
      prec(
        5,
        seq(
          optional(field('name', $._expansion_variable_ref)),
          choice(
            seq(token.immediate('-'), field('default', $._expansion_default_value)),

            seq(token.immediate(':-'), field('default', $._expansion_default_value)),
            seq(token.immediate('+'), field('default', $._expansion_default_value)),
            seq(token.immediate(':+'), field('default', $._expansion_default_value)),
            seq(token.immediate(':='), field('default', $._expansion_default_value)),
            seq(token.immediate('='), field('default', $._expansion_default_value)),
            seq(token.immediate('::='), field('default', $._expansion_default_value)),
            seq(token.immediate('?'), field('default', $._expansion_default_value)),
            seq(token.immediate(':?'), field('default', $._expansion_default_value))
          )
        )
      ),

    expansion_pattern: ($) =>
      seq(
        field('name', $._expansion_variable_ref),
        choice(
          seq(sym('_hash_pattern'), optional(seq(sym('_pattern_suffix_start'), field('pattern', $._param_pattern)))),
          seq(
            sym('_double_hash_pattern'),
            optional(seq(sym('_pattern_suffix_start'), field('pattern', $._param_pattern)))
          ),
          seq(token.immediate('%'), optional(seq(sym('_pattern_suffix_start'), field('pattern', $._param_pattern)))),
          seq(token.immediate('%%'), optional(seq(sym('_pattern_suffix_start'), field('pattern', $._param_pattern)))),
          seq(
            token.immediate(':'),
            sym('_hash_pattern'),
            optional(seq(sym('_pattern_suffix_start'), field('pattern', $._param_pattern)))
          ),
          seq(
            token.immediate(':'),
            sym('_double_hash_pattern'),
            optional(seq(sym('_pattern_suffix_start'), field('pattern', $._param_pattern)))
          ),
          seq(
            token.immediate(':'),
            token.immediate('%'),
            optional(seq(sym('_pattern_suffix_start'), field('pattern', $._param_pattern)))
          ),
          seq(
            token.immediate(':'),
            token.immediate('%%'),
            optional(seq(sym('_pattern_suffix_start'), field('pattern', $._param_pattern)))
          ),
          seq(
            token.immediate('//'),
            sym('_pattern_start'),
            field('pattern', $._param_pattern_no_slash),
            optional(
              seq(
                token.immediate('/'),
                optional(
                  repeat1(choice(field('replacement', $._param_replacement), alias(token.immediate('/'), $.word)))
                )
              )
            )
          ),
          seq(
            token.immediate('/'),
            sym('_pattern_start'),
            field('pattern', $._param_pattern_no_slash),
            optional(
              seq(
                token.immediate('/'),
                optional(
                  repeat1(choice(field('replacement', $._param_replacement), alias(token.immediate('/'), $.word)))
                )
              )
            )
          ),
          seq(
            token.immediate(':'),
            token.immediate('/'),
            sym('_pattern_start'),
            field('pattern', $._param_pattern_no_slash),
            optional(
              seq(
                token.immediate('/'),
                optional(
                  repeat1(choice(field('replacement', $._param_replacement), alias(token.immediate('/'), $.word)))
                )
              )
            )
          )
        )
      ),

    expansion_array: ($) =>
      seq(
        field('name', $._expansion_variable_ref),
        choice(
          seq(token.immediate(':'), token.immediate('|'), field('array', $._literal)),
          seq(token.immediate(':'), token.immediate('*'), field('array', $._literal)),
          seq(token.immediate(':'), token.immediate('^'), field('array', $._literal)),
          seq(token.immediate(':'), token.immediate('^'), token.immediate('^'), field('array', $._literal))
        )
      ),

    // A zero-width end token lets all contexts share the modifier states.
    expansion_modifier: ($) =>
      prec.right(
        4,
        seq(
          repeat1(
            choice(
              token.immediate(/:[aAce]/),
              token.immediate(/:h[0-9]*/),
              token.immediate(/:[lpPqQr]/),

              seq(
                token.immediate(/:g?s\//),
                sym('_pattern_start'),
                field('search', $._param_pattern_no_slash),
                token.immediate('/'),
                optional(field('replace', $._param_replacement)),
                optional(seq(token.immediate('/'), optional(token.immediate(':G'))))
              ),
              token.immediate(/:[&ux]/),
              token.immediate(/:t[0-9]*/),

              sym('_modifier_other')
            )
          ),
          sym('_subst_end')
        )
      ),

    expansion_with_modifier: ($) =>
      seq(optional(field('name', $._expansion_variable_ref)), field('modifier', $.expansion_modifier)),

    // A word can also start with a style character. Consume the prefix
    // before the word lexer takes the entire parameter, e.g. ${+commands[ls]}.
    expansion_style: () => token.nonkeyword(token.immediate(/[#!+]|[=~^]+/)),

    expansion: ($) =>
      seq(
        prec(2, alias(seq(sym('_bare_dollar'), sym('_brace_start')), '${')),
        choice(
          prec.right(10, seq(field('style', $.expansion_style), field('flags', $.expansion_flags), $._expansion_body)),
          prec.right(10, seq(field('style', $.expansion_style), $._expansion_body)),
          prec.left(10, seq(field('flags', $.expansion_flags), $._expansion_body)),

          prec.right(11, seq(field('flags', $.expansion_flags), field('style', $.expansion_style), $._expansion_body)),

          prec.left(9, field('flags', $.expansion_flags)),
          prec.left($._expansion_body)
        ),
        '}'
      ),

    expansion_flags: () => token.immediate(/\(([^()]|\(([^()]|\([^()]*\))*\))+\)/),

    _expansion_body: ($) =>
      prec(
        1,
        choice(
          $.expansion_with_modifier,

          $.expansion_substring,

          $.expansion_pattern,
          $.expansion_default,
          $.expansion_array,

          field('name', choice($._expansion_variable_ref, $.expansion, $.string, $.raw_string, $.command_substitution))
        )
      ),

    _expansion_max_length_variable_ref: ($) =>
      prec.left(
        1,
        seq(
          alias(sym('_bare_dollar'), '$'),
          seq(optional($.expansion_style), choice($._special_variable_name, $._simple_variable_name)),
          optional(seq('[', $._subscript_body, ']'))
        )
      ),

    _expansion_max_length: ($) =>
      seq(
        field('name', $._expansion_variable_ref),
        token.immediate(':'),
        choice(
          seq(field('offset', $._expansion_max_length_expression), optional($._expansion_length)),
          $._expansion_length
        ),
        optional(field('modifier', $.expansion_modifier))
      ),

    _expansion_length: ($) => seq(':', optional(field('length', $._expansion_max_length_expression))),

    _expansion_max_length_expression: ($) =>
      choice(
        alias($._expansion_max_length_variable_ref, $.variable_ref),
        $.number,
        $.arithmetic_expansion,
        $.expansion,
        $.parenthesized_expression,
        $.command_substitution,
        alias(sym('_arithmetic_word'), $.word),
        alias($._arithmetic_subscript, $.subscript),
        sym('arithmetic_char_code'),
        alias($._expansion_max_length_unary_expression, $.unary_expression),
        alias($._expansion_max_length_binary_expression, $.binary_expression)
      ),
    _expansion_max_length_unary_expression: ($) =>
      prec(PREC.PREFIX, seq(field('operator', choice('-', '+')), $._expansion_max_length_expression)),
    _expansion_max_length_binary_expression: ($) => {
      /** @type {OperatorTable} */
      const table = [
        [choice('+', '-'), PREC.ADD],
        [choice('*', '/', '%'), PREC.MULTIPLY],
      ];

      return createBinaryExpression(table, $._expansion_max_length_expression);
    },

    _concatenation_in_expansion_regex: ($) =>
      prec(
        -2,
        seq(
          choice(
            sym('regex'),
            $.dollar_variable,
            $.expansion,
            $.string,
            $.raw_string,
            $.ansi_c_string,
            $.command_substitution,
            alias(sym('_expansion_word'), $.word)
          ),
          repeat1(
            seq(
              choice(sym('_concat'), alias(/`\s*`/, '``')),
              choice(
                sym('regex'),
                $.dollar_variable,
                $.expansion,
                $.string,
                $.raw_string,
                $.ansi_c_string,
                $.command_substitution,
                alias(sym('_expansion_word'), $.word)
              )
            )
          )
        )
      ),

    _concatenation_in_expansion_regex_no_slash: ($) =>
      prec(
        -2,
        seq(
          choice(
            alias(sym('_regex_no_slash'), sym('regex')),
            token.immediate(/\s+/),
            $.dollar_variable,
            $.expansion,
            $.string,
            $.raw_string,
            $.ansi_c_string,
            $.command_substitution,
            alias(sym('_expansion_word'), $.word)
          ),
          repeat1(
            seq(
              choice(sym('_concat'), alias(/`\s*`/, '``')),
              choice(
                alias(sym('_regex_no_slash'), sym('regex')),
                token.immediate(/\s+/),
                $.dollar_variable,
                $.expansion,
                $.string,
                $.raw_string,
                $.ansi_c_string,
                $.command_substitution,
                alias(sym('_expansion_word'), $.word)
              )
            )
          )
        )
      ),

    _concatenation_in_expansion_regex_replacement: ($) =>
      prec(
        -2,
        seq(
          choice(
            alias(sym('_regex_no_slash'), sym('regex')),
            token.immediate(/\s+/),
            $.dollar_variable,
            $.expansion,
            $.string,
            $.raw_string,
            $.ansi_c_string,
            $.command_substitution,
            alias(sym('_expansion_word'), $.word)
          ),
          repeat1(
            seq(
              choice(sym('_concat'), alias(/`\s*`/, '``')),
              choice(
                alias(sym('_regex_no_slash'), sym('regex')),
                $.dollar_variable,
                $.expansion,
                $.string,
                $.raw_string,
                $.ansi_c_string,
                $.command_substitution,
                alias(sym('_expansion_word'), $.word)
              )
            )
          )
        )
      ),

    _raw_command_expansion: ($) => seq(alias(seq(sym('_bare_dollar'), '('), '$('), $._statements, ')'),

    command_substitution: ($) =>
      prec(
        1,
        choice(
          seq(alias(seq(sym('_bare_dollar'), '('), '$('), $._statements, ')'),
          seq(alias(seq(sym('_bare_dollar'), '('), '$('), field('redirect', $.file_redirect), ')'),
          prec(1, seq('`', $._statements, '`'))
        )
      ),

    process_substitution: ($) => seq(choice('<(', '>(', prec(-1, '=(')), $._statements, ')'),

    _extglob_blob: ($) =>
      choice(
        sym('extglob_pattern'),
        seq(sym('extglob_pattern'), repeat1(seq($._extglob_nonpiece, optional(sym('extglob_pattern'))))),

        seq($._extglob_nonpiece, repeat1(seq(sym('extglob_pattern'), optional($._extglob_nonpiece))))
      ),

    _extglob_nonpiece: ($) => choice($.string, $.raw_string, $.expansion, $.variable_ref, $.command_substitution),

    comment: () => token(prec(-20, /#[^\r\n]*/)),

    _comment_word: () =>
      token.immediate(
        prec(
          -8,
          seq(
            choice(noneOf(...SPECIAL_CHARACTERS), seq('\\', noneOf(String.raw`\s`))),
            repeat(choice(noneOf(...SPECIAL_CHARACTERS), seq('\\', noneOf(String.raw`\s`)), String.raw`\ `))
          )
        )
      ),

    _simple_variable_name: () => sym('simple_variable_name'),

    _special_variable_name: () => choice(sym('special_variable_name'), sym('_raw_dollar')),

    // A balanced {...} with no blank, separator, ',' or '.' inside is a
    // literal part of a word in zsh ({}, {b}, x@{upstream}, a{b}c), e.g.
    // `find . -exec ls {} +` in a brace group, where the '}' must not close
    // the group. (With ',' or '..' it's a brace expansion, scanned
    // separately; at a command start '{' opens a group, and the scanner
    // emits that first.)
    _word: () =>
      token(
        seq(
          choice(
            noneOf('#', ':', ...SPECIAL_CHARACTERS),
            seq('\\', noneOf(String.raw`\s`)),
            seq('{', repeat(noneOf(',', '.', ...SPECIAL_CHARACTERS)), '}')
          ),
          repeat(
            choice(
              noneOf(...SPECIAL_CHARACTERS),
              seq('\\', noneOf(String.raw`\s`)),
              String.raw`\ `,
              seq('{', repeat(noneOf(',', '.', ...SPECIAL_CHARACTERS)), '}')
            )
          )
        )
      ),

    word: ($) => $._word,

    _word_with_colon: ($) =>
      prec.right(1, seq($._word, token.immediate(':'), repeat1(choice(token.immediate(':'), $._word)))),

    _word_or_word_with_colon: ($) => choice($.word, alias($._word_with_colon, $.word)),

    _terminator: () =>
      choice(';', /\n/, alias(/&([ \t]*;)?/, '&'), alias(/&!([ \t]*;)?/, '&!'), alias(/&\|([ \t]*;)?/, '&|')),

    _case_body_terminator: () =>
      choice(';', /\n/, alias(/&([ \t]*;)?/, '&'), alias(/&!([ \t]*;)?/, '&!'), alias(/&\|([ \t]*;)?/, '&|')),

    _case_item_statements: ($) =>
      prec(
        1,
        seq(
          repeat(seq($._statement_or_comment, optional($.comment), $._case_body_terminator)),
          $._statement_or_comment,
          optional($.comment),
          optional($._case_body_terminator)
        )
      ),

    _param_pattern: ($) =>
      seq(
        optional(choice(token.immediate('%'), token.immediate('#'))),
        choice(
          alias(sym('_literal_dollar'), $.word),
          $.dollar_variable,
          sym('regex'),
          $.string,
          $.raw_string,
          alias(token.immediate(/\s+/), $.word),

          $.glob_pattern,
          $.expansion,
          $.command_substitution,
          $.arithmetic_expansion,
          $.ansi_c_string,

          alias(sym('_expansion_word'), $.word),
          alias($._concatenation_in_expansion_regex, $.concatenation)
        )
      ),

    _param_pattern_no_slash: ($) =>
      seq(
        optional(choice(token.immediate('%'), token.immediate('#'))),
        choice(
          alias(sym('_literal_dollar'), $.word),
          alias(sym('_regex_no_slash'), sym('regex')),
          alias(token.immediate(/\s+/), $.word),
          alias(sym('_expansion_word'), $.word),
          $.string,
          $.raw_string,

          $.glob_pattern,
          $.expansion,
          $.dollar_variable,
          $.command_substitution,
          $.arithmetic_expansion,
          $.ansi_c_string,

          alias($._concatenation_in_expansion_regex_no_slash, $.concatenation)
        )
      ),

    _param_replacement: ($) =>
      choice(
        alias(token.immediate(/\s+/), $.word),
        alias(sym('_default_word'), $.word),
        alias(sym('_literal_dollar'), $.word),
        alias(prec(-2, repeat1($._special_character)), $.word),
        alias(sym('_regex_no_slash'), sym('regex')),
        alias(sym('_expansion_word'), $.word),
        $.string,
        $.raw_string,
        $.ansi_c_string,
        $.expansion,
        $.variable_ref,
        $.command_substitution,
        $.arithmetic_expansion,
        alias($._concatenation_in_expansion_regex_replacement, $.concatenation),
        $.array
      ),
  },
});

/** @param {...string} characters */
function noneOf(...characters) {
  const negatedString = characters
    .map((c) => {
      if (c === '\\') return String.raw`\\`;
      if (c === '[') return String.raw`\[`;
      if (c === ']') return String.raw`\]`;
      if (c === '^') return String.raw`\^`;
      if (c === '-') return String.raw`\-`;
      return c;
    })
    .join('');
  return new RegExp(`[^${negatedString}]`);
}

/** @param {RuleOrLiteral} rule */
function commaSep(rule) {
  return optional(commaSep1(rule));
}

/** @param {RuleOrLiteral} rule */
function commaSep1(rule) {
  return seq(rule, repeat(seq(token.nonkeyword(','), rule)));
}

/**
 * @param {number} precedence
 * @param {...string} literals
 */
function tokenLiterals(precedence, ...literals) {
  return choice(...literals.map((l) => token(prec(precedence, l))));
}

/**
 * @param {OperatorTable} operators
 * @param {RuleOrLiteral} operand
 * @param {RuleOrLiteral[]} specialCases
 */
function createBinaryExpression(operators, operand, specialCases = []) {
  return choice(
    ...operators.map(([operator, precedence, associativity = 'left']) => {
      const expression = seq(field('left', operand), field('operator', operator), field('right', operand));
      return prec[associativity](precedence, expression);
    }),
    ...specialCases
  );
}

/**
 * @param {'expression' | 'arithmetic'} context
 * @returns {OperatorTable}
 */
function operatorTable(context) {
  const precedences = context === 'expression' ? PREC : ARITHMETIC_PREC;
  // Zsh words may contain punctuation. Arithmetic operators must also
  // match next to operands, for example the minus sign in OPTIND-1.
  const operator = context === 'expression' ? choiceOrOnly : arithmeticOperators;
  return [
    [operator('+=', '-=', '*=', '/=', '%=', '**=', '<<=', '>>=', '&=', '^=', '|='), precedences.UPDATE, 'right'],
    [context === 'expression' ? choice('=', '=~') : operator('='), precedences.ASSIGN, 'right'],
    [operator('||'), precedences.LOGICAL_OR],
    [operator('&&'), precedences.LOGICAL_AND],
    [operator('|'), precedences.BITWISE_OR],
    [operator('^'), precedences.BITWISE_XOR],
    [operator('&'), precedences.BITWISE_AND],
    [operator('==', '!='), precedences.EQUALITY],
    [operator('<', '>', '<=', '>='), precedences.COMPARE],
    [operator('<<', '>>'), precedences.SHIFT],
    [operator('+', '-'), precedences.ADD],
    [operator('*', '/', '%'), precedences.MULTIPLY],
    [operator('**'), precedences.EXPONENT, 'right'],
  ];
}
/**
 * @param {string} first
 * @param {...string} rest
 */
function arithmeticOperators(first, ...rest) {
  return choiceOrOnly(token.nonkeyword(first), ...rest.map((operator) => token.nonkeyword(operator)));
}

/**
 * @param {RuleOrLiteral} first
 * @param {...RuleOrLiteral} rest
 */
function choiceOrOnly(first, ...rest) {
  return rest.length === 0 ? first : choice(first, ...rest);
}
