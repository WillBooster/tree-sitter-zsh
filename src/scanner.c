#include "tree_sitter/array.h"
#include "tree_sitter/parser.h"

#include <string.h>

// Keep in the order of `externals` in grammar.js.
enum TokenType {
    // Zero-width tokens after a part of a word or operand
    CONCAT,
    WORD_END,
    // Statements
    NEWLINE,
    SHORT_BODY_START,
    IN_AFTER_NEWLINE,
    VARIABLE_NAME,
    EMPTY_VALUE,
    PRIVATE,
    FUNCTION_NAMES_START,
    FILE_DESCRIPTOR,
    BLOCK_START,
    BLOCK_END,
    BLOCK_ELSE,
    BLOCK_ELIF,
    CASE_OPEN,
    CASE_PATTERN_START,
    HEREDOC_DELIMITER,
    INDENTED_HEREDOC_DELIMITER,
    HEREDOC_BODY_START,
    HEREDOC_CONTENT,
    HEREDOC_END,
    // Words
    GLOB_GROUP,
    GLOB_QUALIFIER,
    GLOB_MODIFIER,
    GLOB_FLAGS,
    BRACE_RANGE_START,
    WORD_BRACE_START,
    WORD_BRACE_END,
    STRING_START,
    STRING_END,
    BACKQUOTE_START,
    BACKQUOTE_END,
    PROCESS_START,
    // Expansions
    DOLLAR,
    LITERAL_DOLLAR,
    EXPANSION_START,
    EXPANSION_END,
    COMMAND_START,
    COMMAND_END,
    ARITHMETIC_EXPANSION_START,
    BRACKET_ARITHMETIC_START,
    EXPANSION_STYLE,
    HASH_PARAMETER,
    DEFAULT_OPERATOR,
    PATTERN_OPERATOR,
    SUBSTITUTE_OPERATOR,
    SUBSTITUTE_SEPARATOR,
    ARRAY_OPERATOR,
    SUBSTRING_OPERATOR,
    MODIFIER,
    MODIFIER_SUBSTITUTE_START,
    MODIFIER_SUBSTITUTE_END,
    // Subscripts and arithmetic
    SUBSCRIPT_START,
    SUBSCRIPT_TEXT_START,
    SUBSCRIPT_END,
    SUBSCRIPT_FLAGS,
    SUBSCRIPT_PATTERN_FLAGS,
    ARRAY_STAR,
    ARRAY_AT,
    ARITHMETIC_COMMAND_START,
    ARITHMETIC_CLOSE,
    ARITHMETIC_END,
    ARITHMETIC_CALL_START,
    CHARACTER_CODE,
    // Tests and text
    TEST_OPERATOR,
    TEST_LOGICAL_OPERATOR,
    TEST_ARITHMETIC_OPERATOR,
    TEST_PATTERN_OPERATOR,
    TEXT,
    ERROR_RECOVERY,
};

// The open constructs decide how the scanner reads the text and whether a part
// of a word is the last one. The validity of `_concat` and `_short_body_start`
// does not, because the generator merges parse states that differ only in them
// (`mergeableExternals` in grammar.js).
typedef enum {
    CTX_NONE,
    // Lists of statements
    CTX_COMMAND,   // $(...) <(...)
    CTX_BLOCK,     // {...}
    CTX_BACKQUOTE, // `...`
    // Text with expansions
    CTX_STRING,
    CTX_HEREDOC,
    // Arithmetic
    CTX_ARITHMETIC,
    CTX_SUBSCRIPT,
    CTX_SUBSTRING, // the numbers in ${x:1:2}
    // ${...} before an operand
    CTX_PARAMETER,
    // Operands: text up to a delimiter
    CTX_VALUE,                // ${x:-...}
    CTX_PATTERN,              // ${x#...}
    CTX_SUBSTITUTE,           // ${x/...
    CTX_REPLACEMENT,          // ${x/a/...}
    CTX_MODIFIER_SEARCH,      // $x:s/...
    CTX_MODIFIER_REPLACEMENT, // $x:s/a/...
    CTX_SUBSCRIPT_TEXT,       // $x[a b]
    CTX_SUBSCRIPT_PATTERN,    // $x[(r)...]
    CTX_TEST_PATTERN,         // [[ $x = ... ]]
    CTX_REGEX,                // [[ $x =~ ... ]]
    CTX_CASE_PATTERN,
    // Groups inside an operand or a word
    CTX_GROUP,      // (...)
    CTX_BRACKET,    // [...]
    CTX_WORD_BRACE, // {...}
} Context;

typedef Array(char) String;

typedef struct {
    bool is_raw;
    bool started;
    bool allows_indent;
    String delimiter;
} Heredoc;

typedef struct {
    Array(uint8_t) contexts;
    Array(Heredoc) heredocs;
    bool at_heredoc_line_start;
} Scanner;

// The most characters that a decision about one token reads ahead. It keeps
// the time linear where many brackets stay open.
#define LOOKAHEAD_LIMIT 1024

static inline void advance(TSLexer *lexer) { lexer->advance(lexer, false); }

static inline void skip(TSLexer *lexer) { lexer->advance(lexer, true); }

static inline bool is_one_of(int32_t c, const char *characters) {
    for (; *characters; characters++) {
        if (*characters == c)
            return true;
    }
    return false;
}

// The classes hold only ASCII characters, as in the grammar. Those of
// `wctype.h` depend on the C library and the locale.
static inline bool is_space(int32_t c) {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

static inline bool is_digit(int32_t c) { return c >= '0' && c <= '9'; }

static inline bool is_letter(int32_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static inline bool is_name_character(int32_t c) {
    return is_letter(c) || is_digit(c) || c == '_';
}

static inline bool starts_name(TSLexer *lexer) {
    return is_letter(lexer->lookahead) || lexer->lookahead == '_';
}

static inline bool is_blank(int32_t c) { return c == ' ' || c == '\t'; }

static void advance_blanks(TSLexer *lexer) {
    while (is_blank(lexer->lookahead))
        advance(lexer);
}

static void advance_digits(TSLexer *lexer) {
    while (is_digit(lexer->lookahead))
        advance(lexer);
}

static void advance_name(TSLexer *lexer) {
    while (is_name_character(lexer->lookahead))
        advance(lexer);
}

static void skip_spaces(TSLexer *lexer) {
    while (is_space(lexer->lookahead))
        skip(lexer);
}

static inline bool ends_word(TSLexer *lexer) {
    return lexer->eof(lexer) || is_space(lexer->lookahead) ||
           is_one_of(lexer->lookahead, ";&|<>()");
}

static inline bool finish(TSLexer *lexer, enum TokenType token) {
    lexer->result_symbol = token;
    return true;
}

static inline bool finish_here(TSLexer *lexer, enum TokenType token) {
    lexer->mark_end(lexer);
    return finish(lexer, token);
}

static inline Context current(Scanner *scanner) {
    return scanner->contexts.size ? *array_back(&scanner->contexts) : CTX_NONE;
}

static inline void enter(Scanner *scanner, Context context) {
    array_push(&scanner->contexts, context);
}

static inline void leave(Scanner *scanner) {
    if (scanner->contexts.size)
        (void)array_pop(&scanner->contexts);
}

static inline void replace_context(Scanner *scanner, Context context) {
    leave(scanner);
    enter(scanner, context);
}

// Leaves the innermost `context` and whatever is open inside it.
static void leave_through(Scanner *scanner, Context context) {
    for (uint32_t i = scanner->contexts.size; i > 0; i--) {
        if (*array_get(&scanner->contexts, i - 1) == context) {
            scanner->contexts.size = i - 1;
            return;
        }
    }
}

static inline bool holds_statements(Context context) {
    return context <= CTX_BACKQUOTE;
}

static inline bool is_group(Context context) { return context >= CTX_GROUP; }

static inline bool is_operand(Context context) {
    return context >= CTX_VALUE && context <= CTX_CASE_PATTERN;
}

static inline bool is_arithmetic(Context context) {
    return context >= CTX_ARITHMETIC && context <= CTX_SUBSTRING;
}

// The context around the groups that are open in a word or operand
static uint32_t root_index(Scanner *scanner) {
    uint32_t i = scanner->contexts.size;
    while (i > 0 && is_group(*array_get(&scanner->contexts, i - 1)))
        i--;
    return i;
}

static inline Context context_at(Scanner *scanner, uint32_t index) {
    return index ? *array_get(&scanner->contexts, index - 1) : CTX_NONE;
}

static inline Context root(Scanner *scanner) {
    return context_at(scanner, root_index(scanner));
}

static bool in_double_quotes(Scanner *scanner) {
    uint32_t i = scanner->contexts.size;
    while (i > 0 && !holds_statements(context_at(scanner, i)) &&
           context_at(scanner, i) != CTX_STRING) {
        i--;
    }
    return context_at(scanner, i) == CTX_STRING;
}

// "${x:-it's}" and "${x/a/'}": inside double quotes a single quote is literal
// in a value and in a replacement.
static bool single_quote_is_literal(Scanner *scanner) {
    Context context = root(scanner);
    return (context == CTX_VALUE || context == CTX_REPLACEMENT ||
            context == CTX_MODIFIER_REPLACEMENT) &&
           in_double_quotes(scanner);
}

static inline bool in_braces(Scanner *scanner) {
    uint32_t i = root_index(scanner);
    if (context_at(scanner, i) == CTX_MODIFIER_SEARCH ||
        context_at(scanner, i) == CTX_MODIFIER_REPLACEMENT) {
        i--;
    }
    return context_at(scanner, i) == CTX_PARAMETER ||
           context_at(scanner, i) == CTX_SUBSTRING;
}

// Skips blanks and line continuations, and line breaks where they do not end a
// statement. Returns false at a backslash that starts a word.
static bool skip_blanks(TSLexer *lexer, const bool *valid_symbols) {
    for (;;) {
        int32_t c = lexer->lookahead;
        if (c == '\\') {
            lexer->mark_end(lexer);
            skip(lexer);
            if (lexer->lookahead == '\r')
                skip(lexer);
            if (lexer->lookahead != '\n')
                return false;
        } else if (lexer->eof(lexer) || !is_space(c) ||
                   (c == '\n' && valid_symbols[NEWLINE])) {
            return true;
        }
        skip(lexer);
    }
}

/* ------------------------------ Here-documents -----------------------------
 */

static bool scan_heredoc_delimiter(Scanner *scanner, TSLexer *lexer,
                                   bool allows_indent) {
    while (is_blank(lexer->lookahead))
        skip(lexer);
    if (scanner->heredocs.size == UINT8_MAX)
        return false;
    Heredoc heredoc = {.allows_indent = allows_indent};
    array_init(&heredoc.delimiter);
    int32_t quote = 0;
    while (!lexer->eof(lexer) && lexer->lookahead != '\n' &&
           (quote || !ends_word(lexer))) {
        int32_t c = lexer->lookahead;
        advance(lexer);
        if (quote ? c == quote : (c == '\'' || c == '"')) {
            quote = quote ? 0 : c;
            heredoc.is_raw = true;
            continue;
        }
        if (c == '\\' && quote != '\'') {
            heredoc.is_raw = true;
            if (lexer->eof(lexer))
                break;
            c = lexer->lookahead;
            advance(lexer);
        }
        array_push(&heredoc.delimiter, (char)c);
    }
    if (heredoc.delimiter.size == 0 && !heredoc.is_raw)
        return false;
    array_push(&scanner->heredocs, heredoc);
    return finish_here(lexer, allows_indent ? INDENTED_HEREDOC_DELIMITER
                                            : HEREDOC_DELIMITER);
}

// Bodies follow in the order of their operators, but a body that a substitution
// in another body holds comes first.
static Heredoc *find_heredoc(Scanner *scanner, bool started) {
    for (uint32_t i = 0; i < scanner->heredocs.size; i++) {
        Heredoc *heredoc = array_get(
            &scanner->heredocs, started ? scanner->heredocs.size - 1 - i : i);
        if (heredoc->started == started)
            return heredoc;
    }
    return NULL;
}

static void remove_heredoc(Scanner *scanner, Heredoc *heredoc) {
    array_delete(&heredoc->delimiter);
    array_erase(&scanner->heredocs,
                (uint32_t)(heredoc - scanner->heredocs.contents));
}

static bool match_heredoc_delimiter(Heredoc *heredoc, TSLexer *lexer) {
    while (heredoc->allows_indent && lexer->lookahead == '\t')
        advance(lexer);
    for (uint32_t i = 0; i < heredoc->delimiter.size; i++) {
        if (lexer->eof(lexer) ||
            (char)lexer->lookahead != *array_get(&heredoc->delimiter, i)) {
            return false;
        }
        advance(lexer);
    }
    return lexer->eof(lexer) || lexer->lookahead == '\n' ||
           lexer->lookahead == '\r';
}

static bool scan_dollar(Scanner *scanner, TSLexer *lexer,
                        const bool *valid_symbols);
static bool scan_backquote_start(Scanner *scanner, TSLexer *lexer);

// With the lexer behind a `$`: whether the two form an expansion.
static bool starts_expansion(TSLexer *lexer) {
    int32_t c = lexer->lookahead;
    if (is_name_character(c) || is_one_of(c, "{(*@#?$!-"))
        return true;
    // `$=name`, `$~name`, `$^name` and `$+name`
    if (!is_one_of(c, "=~^+"))
        return false;
    while (is_one_of(lexer->lookahead, "=~^+"))
        advance(lexer);
    return is_name_character(lexer->lookahead) ||
           is_one_of(lexer->lookahead, "*@#{");
}

static bool finish_heredoc(Scanner *scanner, TSLexer *lexer, Heredoc *heredoc) {
    remove_heredoc(scanner, heredoc);
    leave_through(scanner, CTX_HEREDOC);
    return finish_here(lexer, HEREDOC_END);
}

static bool scan_heredoc_body_start(Scanner *scanner, TSLexer *lexer) {
    Heredoc *heredoc = find_heredoc(scanner, false);
    if (!heredoc)
        return false;
    while (lexer->lookahead != '\n' && is_space(lexer->lookahead))
        skip(lexer);
    if (lexer->lookahead != '\n')
        return false;
    skip(lexer);
    heredoc->started = true;
    scanner->at_heredoc_line_start = true;
    enter(scanner, CTX_HEREDOC);
    return finish_here(lexer, HEREDOC_BODY_START);
}

static bool scan_heredoc_content(Scanner *scanner, TSLexer *lexer,
                                 const bool *valid_symbols, Heredoc *heredoc) {
    bool consumed = false;
    bool at_line_start = scanner->at_heredoc_line_start;
    scanner->at_heredoc_line_start = false;
    lexer->result_symbol = HEREDOC_CONTENT;
    for (;;) {
        lexer->mark_end(lexer);
        if (at_line_start) {
            int32_t first = lexer->lookahead;
            if (match_heredoc_delimiter(heredoc, lexer)) {
                scanner->at_heredoc_line_start = consumed;
                return consumed || finish_heredoc(scanner, lexer, heredoc);
            }
            // The line can start like the delimiter.
            consumed |= heredoc->delimiter.size > 0 &&
                        (first == *array_get(&heredoc->delimiter, 0) ||
                         (heredoc->allows_indent && first == '\t'));
            lexer->mark_end(lexer);
        }
        if (lexer->eof(lexer))
            return consumed || finish_heredoc(scanner, lexer, heredoc);
        int32_t c = lexer->lookahead;
        bool is_special = !heredoc->is_raw && is_one_of(c, "$`");
        if (is_special && !consumed) {
            if (c == '`')
                return scan_backquote_start(scanner, lexer);
            if (scan_dollar(scanner, lexer, valid_symbols))
                return true;
            lexer->result_symbol = HEREDOC_CONTENT;
        } else {
            advance(lexer);
            if (is_special && (c == '`' || starts_expansion(lexer)))
                return true;
            if (c == '\\' && !heredoc->is_raw && !lexer->eof(lexer))
                advance(lexer);
        }
        consumed = true;
        at_line_start = c == '\n';
    }
}

/* ------------------------------- Lookahead -------------------------------- */

static bool skip_quoted(TSLexer *lexer, uint32_t *length) {
    int32_t quote = lexer->lookahead;
    advance(lexer);
    while (lexer->lookahead != quote) {
        if (lexer->eof(lexer) || ++*length > LOOKAHEAD_LIMIT)
            return false;
        if (lexer->lookahead == '\\' && quote != '\'')
            advance(lexer);
        advance(lexer);
    }
    advance(lexer);
    return true;
}

typedef struct {
    int32_t first; // the first two characters inside
    int32_t second;
    bool closed;
    bool is_empty;      // holds only blanks
    bool has_blank;     // a blank outside expansions
    bool has_bar;       // a `|` outside nested groups
    bool has_comma;
    bool has_group;     // a nested group
    bool has_expansion; // an expansion or a quote
} Group;

// Reads the rest of a group, from behind its opening bracket through the
// matching closing one.
static Group read_group(TSLexer *lexer, int32_t open, int32_t close) {
    Group group = {.is_empty = true};
    uint32_t depth = 1;
    uint32_t expansion_depth = 0; // brackets that are open since a `$(` or `${`
    for (uint32_t length = 0; !lexer->eof(lexer) && length < LOOKAHEAD_LIMIT;
         length++) {
        int32_t c = lexer->lookahead;
        if (length == 0)
            group.first = c;
        if (length == 1)
            group.second = c;
        if (c == '\'' || c == '"' || c == '`') {
            group.has_expansion = true;
            group.is_empty = false;
            if (!skip_quoted(lexer, &length))
                return group;
            continue;
        }
        advance(lexer);
        if (is_space(c)) {
            group.has_blank |= expansion_depth == 0;
            continue;
        }
        if (expansion_depth > 0) {
            if (c == '(' || c == '{')
                expansion_depth++;
            else if (c == ')' || c == '}')
                expansion_depth--;
            if (expansion_depth == 1)
                expansion_depth = 0;
        } else if (c == '$' && is_one_of(lexer->lookahead, "({")) {
            expansion_depth = 1;
        }
        if (c == close && --depth == 0) {
            group.closed = true;
            return group;
        }
        group.is_empty = false;
        if (c == '\\') {
            advance(lexer);
        } else if (c == '$' && (is_name_character(lexer->lookahead) ||
                                is_one_of(lexer->lookahead, "{(*@#'"))) {
            group.has_expansion = true;
        } else if (c == '|' && depth == 1) {
            group.has_bar = true;
        } else if (c == ',') {
            group.has_comma = true;
        } else if (c == open) {
            group.has_group = true;
            depth++;
        }
    }
    return group;
}

static bool skip_group(TSLexer *lexer, int32_t open, int32_t close) {
    advance(lexer);
    return read_group(lexer, open, close).closed;
}

// With the lexer behind a `(`: whether a second one starts arithmetic, unlike
// the two in `((a) | b)`, which are closed apart.
static bool scan_double_parenthesis(TSLexer *lexer) {
    if (lexer->lookahead != '(')
        return false;
    advance(lexer);
    return !read_group(lexer, '(', ')').closed || lexer->lookahead == ')';
}

/* ------------------------------- Statements ------------------------------- */

// The longest word that the scanner compares with reserved words
#define KEYWORD_LENGTH 8

typedef struct {
    char text[KEYWORD_LENGTH];
    uint32_t length;
    bool is_number;
} Name;

static Name read_name(TSLexer *lexer) {
    Name name = {.is_number = true};
    while (is_name_character(lexer->lookahead)) {
        if (name.length < KEYWORD_LENGTH) {
            name.text[name.length] = (char)lexer->lookahead;
        }
        name.is_number &= is_digit(lexer->lookahead);
        name.length++;
        advance(lexer);
    }
    return name;
}

static inline bool name_equals(const Name *name, const char *word) {
    return strlen(word) == name->length &&
           memcmp(name->text, word, name->length) == 0;
}

// Whether the word just read is a reserved word that can follow a complete
// statement.
static bool is_closing_word(TSLexer *lexer, const Name *name) {
    static const char *const WORDS[] = {"then", "do",   "done", "fi",
                                        "else", "elif", "esac", "end"};
    if (!ends_word(lexer) && lexer->lookahead != '{' &&
        lexer->lookahead != '}') {
        return false;
    }
    for (unsigned i = 0; i < sizeof(WORDS) / sizeof(WORDS[0]); i++) {
        if (name_equals(name, WORDS[i]))
            return true;
    }
    return false;
}

// Zsh reserves `private` only after a script has loaded `zsh/param/private`, so
// it can also be the name of a function. The scanner cannot see the module and
// goes by the syntax: a declaration if options and names follow, up to the
// first assignment or the end of the command.
static bool scan_private(TSLexer *lexer) {
    lexer->mark_end(lexer);
    lexer->result_symbol = PRIVATE;
    bool has_name = false;
    while (is_blank(lexer->lookahead)) {
        advance_blanks(lexer);
        bool is_option =
            !has_name && (lexer->lookahead == '-' || lexer->lookahead == '+');
        if (is_option) {
            advance(lexer);
        } else if (starts_name(lexer)) {
            has_name = true;
        } else {
            break;
        }
        advance_name(lexer);
        if (!is_option && is_one_of(lexer->lookahead, "=+["))
            return true;
    }
    return has_name &&
           (lexer->eof(lexer) || is_one_of(lexer->lookahead, "\n\r;&|)}`#"));
}

// The characters of a function name besides those of a variable name
#define FUNCTION_NAME_PUNCTUATION "-:."

// Whether `()` follows the start of a function name just read, or further names
// in the same line: `a b () { ... }` defines two functions. The names can be
// reserved words such as `local`, but `time () { ... }` runs an anonymous
// function.
static bool precedes_function_parentheses(TSLexer *lexer, const Name *name) {
    static const char *const WORDS[] = {
        "function", "time", "coproc", "repeat", "if",   "then", "elif",
        "else",     "for",  "foreach", "select", "while", "until", "do",
    };
    if (!is_one_of(lexer->lookahead, FUNCTION_NAME_PUNCTUATION)) {
        for (unsigned i = 0; i < sizeof(WORDS) / sizeof(WORDS[0]); i++) {
            if (name_equals(name, WORDS[i]))
                return false;
        }
    }
    for (uint32_t length = 0;
         length < LOOKAHEAD_LIMIT &&
         (is_name_character(lexer->lookahead) || is_blank(lexer->lookahead) ||
          is_one_of(lexer->lookahead, FUNCTION_NAME_PUNCTUATION));
         length++) {
        advance(lexer);
    }
    if (lexer->lookahead != '(')
        return false;
    advance(lexer);
    advance_blanks(lexer);
    return lexer->lookahead == ')';
}

// Whether a word here would start the body of `if [[ a ]] b`, because it cannot
// be an argument.
static inline bool starts_short_body(const bool *valid_symbols) {
    return valid_symbols[SHORT_BODY_START] && !valid_symbols[STRING_START] &&
           !valid_symbols[BLOCK_START];
}

// A word that starts with a character of a function name, where a statement or
// an argument of a declaration can start. The caller has marked its start.
// code-gauge-allow functionCognitiveComplexity -- a list of independent cases
static bool scan_name(TSLexer *lexer, const bool *valid_symbols) {
    Name name = read_name(lexer);
    int32_t c = lexer->lookahead;
    if (name.is_number && (c == '<' || c == '>')) {
        return valid_symbols[FILE_DESCRIPTOR] &&
               finish_here(lexer, FILE_DESCRIPTOR);
    }
    // `if [[ a ]] then`: no separator is necessary after a compound command.
    if (valid_symbols[NEWLINE] &&
        (valid_symbols[PRIVATE] || !valid_symbols[STRING_START]) &&
        is_closing_word(lexer, &name)) {
        return finish(lexer, NEWLINE);
    }
    if (starts_short_body(valid_symbols)) {
        return !name_equals(&name, "always") && finish(lexer, SHORT_BODY_START);
    }
    if (valid_symbols[PRIVATE] && name_equals(&name, "private") &&
        is_blank(c)) {
        return scan_private(lexer);
    }
    if (valid_symbols[FUNCTION_NAMES_START] &&
        (is_blank(c) || is_one_of(c, "(" FUNCTION_NAME_PUNCTUATION))) {
        return precedes_function_parentheses(lexer, &name) &&
               finish(lexer, FUNCTION_NAMES_START);
    }
    if (!valid_symbols[VARIABLE_NAME])
        return false;
    if (c != '=' && c != '+' && c != '[')
        return false;
    lexer->mark_end(lexer);
    lexer->result_symbol = VARIABLE_NAME;
    if (c == '[') {
        if (!skip_group(lexer, '[', ']'))
            return false;
        c = lexer->lookahead;
    }
    if (c == '+') {
        advance(lexer);
        c = lexer->lookahead;
    }
    return c == '=';
}

// The end of a statement: line breaks, or an empty token where the statement
// is the last one before a closing token. Returns false if there is none.
static bool scan_newline(Scanner *scanner, TSLexer *lexer,
                         const bool *valid_symbols) {
    int32_t c = lexer->lookahead;
    lexer->mark_end(lexer);
    lexer->result_symbol = NEWLINE;
    if (c == '\n') {
        skip_spaces(lexer);
        lexer->mark_end(lexer);
        if (valid_symbols[IN_AFTER_NEWLINE] && lexer->lookahead == 'i') {
            Name name = read_name(lexer);
            if (name_equals(&name, "in") && ends_word(lexer)) {
                return finish_here(lexer, IN_AFTER_NEWLINE);
            }
        }
        return true;
    }
    return lexer->eof(lexer) || c == ')' ||
           (c == '}' && current(scanner) == CTX_BLOCK) ||
           (c == '`' && current(scanner) == CTX_BACKQUOTE);
}

static bool scan_block_end(Scanner *scanner, TSLexer *lexer,
                           const bool *valid_symbols) {
    advance(lexer);
    leave(scanner);
    lexer->mark_end(lexer);
    lexer->result_symbol = BLOCK_END;
    // Only on the same line: on a later line an `else` belongs to an enclosing
    // `if ... then ... else`.
    if (valid_symbols[BLOCK_ELSE]) {
        while (is_blank(lexer->lookahead) || lexer->lookahead == '\\') {
            bool continues_line = lexer->lookahead == '\\';
            advance(lexer);
            if (continues_line && lexer->lookahead != '\n')
                return true;
            if (continues_line)
                advance(lexer);
        }
        if (lexer->lookahead == 'e') {
            Name name = read_name(lexer);
            if (ends_word(lexer) || is_one_of(lexer->lookahead, "{[")) {
                if (name_equals(&name, "else")) {
                    return finish_here(lexer, BLOCK_ELSE);
                }
                if (name_equals(&name, "elif")) {
                    return finish_here(lexer, BLOCK_ELIF);
                }
            }
        }
    }
    return true;
}

// The start of an item of a `case` statement: its optional parenthesis, or its
// first pattern, which can start with a group: `(a|b)*)`.
static bool scan_case_item(Scanner *scanner, TSLexer *lexer,
                           const bool *valid_symbols) {
    int32_t c = lexer->lookahead;
    // After the optional parenthesis, `#` starts a pattern, not a comment.
    if (lexer->eof(lexer) || c == ';' ||
        (c == '#' && valid_symbols[CASE_OPEN])) {
        return false;
    }
    lexer->mark_end(lexer);
    if (valid_symbols[CASE_OPEN]) {
        if (c == 'e') {
            Name name = read_name(lexer);
            if (name_equals(&name, "esac") && ends_word(lexer))
                return false;
        } else if (c == '(') {
            bool closed = skip_group(lexer, '(', ')');
            if (!closed || lexer->eof(lexer) || lexer->lookahead == ';' ||
                is_space(lexer->lookahead)) {
                return finish(lexer, CASE_OPEN);
            }
        }
    }
    enter(scanner, CTX_CASE_PATTERN);
    return finish(lexer, CASE_PATTERN_START);
}

/* ------------------------------ Dollar signs ------------------------------ */

// With the lexer at a `$`. An expansion starts here, or the `$` is literal.
static bool scan_dollar(Scanner *scanner, TSLexer *lexer,
                        const bool *valid_symbols) {
    lexer->mark_end(lexer);
    advance(lexer);
    int32_t c = lexer->lookahead;
    if (c == '\'' && current(scanner) != CTX_STRING)
        return false;
    if (c == '(') {
        // The kind depends on text behind the token, so the token is empty and
        // a literal one follows it.
        advance(lexer);
        bool is_arithmetic = scan_double_parenthesis(lexer);
        enter(scanner, is_arithmetic ? CTX_ARITHMETIC : CTX_COMMAND);
        return finish(lexer, is_arithmetic ? ARITHMETIC_EXPANSION_START
                                           : COMMAND_START);
    }
    lexer->mark_end(lexer);
    if (c == '{') {
        advance(lexer);
        enter(scanner, CTX_PARAMETER);
        return finish_here(lexer, EXPANSION_START);
    }
    if (c == '[' && valid_symbols[BRACKET_ARITHMETIC_START]) {
        advance(lexer);
        enter(scanner, CTX_SUBSCRIPT);
        return finish_here(lexer, BRACKET_ARITHMETIC_START);
    }
    if (starts_expansion(lexer))
        return valid_symbols[DOLLAR] && finish(lexer, DOLLAR);
    return valid_symbols[LITERAL_DOLLAR] && finish(lexer, LITERAL_DOLLAR);
}

// After `$` or `${`: a prefix that changes the expansion, or the parameter `#`.
static bool scan_expansion_style(Scanner *scanner, TSLexer *lexer) {
    if (lexer->lookahead == '#') {
        advance(lexer);
        lexer->mark_end(lexer);
        int32_t c = lexer->lookahead;
        bool is_length =
            current(scanner) == CTX_PARAMETER
                ? is_name_character(c) || is_one_of(c, "*@#?$!-{(\"'^=~+")
                : is_name_character(c) || is_one_of(c, "*@");
        return finish(lexer, is_length ? EXPANSION_STYLE : HASH_PARAMETER);
    }
    if (!is_one_of(lexer->lookahead, "=~^+"))
        return false;
    while (is_one_of(lexer->lookahead, "=~^+"))
        advance(lexer);
    return finish_here(lexer, EXPANSION_STYLE);
}

/* -------------------------------- Modifiers --------------------------------
 */

static bool skip_to_delimiter(TSLexer *lexer, int32_t delimiter) {
    while (!lexer->eof(lexer) && lexer->lookahead != delimiter &&
           lexer->lookahead != '\n' && lexer->lookahead != '}') {
        if (lexer->lookahead == '\\')
            advance(lexer);
        advance(lexer);
    }
    if (lexer->lookahead != delimiter)
        return false;
    advance(lexer);
    return true;
}

static int32_t closing_delimiter(int32_t open) {
    switch (open) {
    case '[':
        return ']';
    case '(':
        return ')';
    case '<':
        return '>';
    default:
        return open;
    }
}

// `:h`, `:t2`, `:s/a/b/` and so on, with the lexer after the colon, whose start
// the caller has marked. The text of a substitution with a delimiter other than
// `/` stays in the token.
static bool scan_modifier(Scanner *scanner, TSLexer *lexer,
                          const bool *valid_symbols) {
    bool repeats = false;
    if (is_one_of(lexer->lookahead, "fF")) {
        bool counted = lexer->lookahead == 'F';
        advance(lexer);
        if (counted) {
            int32_t delimiter = lexer->lookahead;
            if (lexer->eof(lexer) || is_name_character(delimiter) ||
                is_space(delimiter)) {
                return false;
            }
            advance(lexer);
            if (!skip_to_delimiter(lexer, closing_delimiter(delimiter))) {
                return false;
            }
        }
        repeats = true;
    } else if (is_one_of(lexer->lookahead, "wW")) {
        advance(lexer);
        repeats = true;
    }
    if (is_one_of(lexer->lookahead, "aAcehlPqQrtu&")) {
        bool takes_count = is_one_of(lexer->lookahead, "ht");
        advance(lexer);
        while (takes_count && is_digit(lexer->lookahead)) {
            advance(lexer);
        }
        // `${x:len}` is a substring
        if (in_braces(scanner) && is_name_character(lexer->lookahead)) {
            return false;
        }
        return finish_here(lexer, MODIFIER);
    }
    if (lexer->lookahead == 'g') {
        advance(lexer);
        if (lexer->lookahead == '&') {
            advance(lexer);
            return finish_here(lexer, MODIFIER);
        }
    }
    if (lexer->lookahead != 's')
        return false;
    advance(lexer);
    int32_t delimiter = lexer->lookahead;
    if (lexer->eof(lexer) || is_letter(delimiter) || is_digit(delimiter) ||
        is_space(delimiter) || delimiter == '}') {
        return false;
    }
    advance(lexer);
    if (delimiter == '/' && !repeats) {
        if (!valid_symbols[MODIFIER_SUBSTITUTE_START])
            return false;
        enter(scanner, CTX_MODIFIER_SEARCH);
        return finish_here(lexer, MODIFIER_SUBSTITUTE_START);
    }
    if (!skip_to_delimiter(lexer, delimiter))
        return false;
    // The replacement runs to the next delimiter or the end of the word.
    while (!lexer->eof(lexer) && lexer->lookahead != delimiter &&
           !is_space(lexer->lookahead) && !is_one_of(lexer->lookahead, "}\"")) {
        if (lexer->lookahead == '\\')
            advance(lexer);
        advance(lexer);
    }
    if (lexer->lookahead == delimiter)
        advance(lexer);
    return finish_here(lexer, MODIFIER);
}

/* ------------------------------- Subscripts ------------------------------- */

static bool scan_subscript_flags(Scanner *scanner, TSLexer *lexer,
                                 const bool *valid_symbols) {
    bool is_pattern = false;
    lexer->mark_end(lexer);
    advance(lexer);
    if (lexer->lookahead == ')')
        return false;
    while (lexer->lookahead != ')') {
        int32_t flag = lexer->lookahead;
        if (!is_one_of(flag, "wpferRiIkKsnb"))
            return false;
        advance(lexer);
        if (is_one_of(flag, "rRiIkK")) {
            is_pattern = true;
        } else if (is_one_of(flag, "snb")) {
            int32_t delimiter = lexer->lookahead;
            if (lexer->eof(lexer) || delimiter == ')' || is_space(delimiter)) {
                return false;
            }
            advance(lexer);
            if (delimiter == '{')
                delimiter = '}';
            if (delimiter == '}') {
                while (lexer->lookahead != '}') {
                    if (lexer->eof(lexer) || lexer->lookahead == '\n') {
                        return false;
                    }
                    advance(lexer);
                }
                advance(lexer);
            } else if (!skip_to_delimiter(lexer,
                                          closing_delimiter(delimiter))) {
                return false;
            }
        }
    }
    advance(lexer);
    if (is_pattern)
        replace_context(scanner, CTX_SUBSCRIPT_PATTERN);
    enum TokenType token =
        is_pattern ? SUBSCRIPT_PATTERN_FLAGS : SUBSCRIPT_FLAGS;
    return valid_symbols[token] && finish_here(lexer, token);
}

typedef enum {
    ARITHMETIC_SUBSCRIPT,
    TEXT_SUBSCRIPT,
    UNCLOSED_SUBSCRIPT
} Subscript;

// Skips a string, a nested subscript, a group or an expansion, whose `$` is
// already read.
static bool skip_subscript_part(TSLexer *lexer, uint32_t *length) {
    int32_t c = lexer->lookahead;
    if (c == '"')
        return skip_quoted(lexer, length);
    if (c == '[')
        return skip_group(lexer, '[', ']');
    if (c == '{' || c == '(')
        return skip_group(lexer, c, c == '{' ? '}' : ')');
    while (is_one_of(lexer->lookahead, "#+=~^"))
        advance(lexer);
    if (is_one_of(lexer->lookahead, "*@?$!-"))
        advance(lexer);
    return true;
}

// Zsh decides by the type of the parameter whether `zle-line-init` or `i-1` is a
// key. Text is arithmetic only with evidence, which is a blank, a number at the
// start, an expansion behind a leading minus or a name with its own subscript,
// and only if all of it can be operands and operators.
static Subscript read_subscript(TSLexer *lexer, Context context) {
    int32_t first = lexer->lookahead;
    if (first == '(') { // flags or arithmetic
        advance(lexer);
        return lexer->lookahead == '#' ? TEXT_SUBSCRIPT : ARITHMETIC_SUBSCRIPT;
    }
    if (first == '*' || first == '@') {
        advance(lexer);
        return lexer->lookahead == ']' ? ARITHMETIC_SUBSCRIPT : TEXT_SUBSCRIPT;
    }
    enum { OPERATOR, NUMBER, NAME, EXPANSION } last = OPERATOR;
    bool after_blank = false;
    bool is_ternary = false;
    bool is_arithmetic = is_digit(first);
    for (uint32_t length = 0; length < LOOKAHEAD_LIMIT; length++) {
        int32_t c = lexer->lookahead;
        if (lexer->eof(lexer) || (c == '\n' && context != CTX_PARAMETER))
            return UNCLOSED_SUBSCRIPT;
        if (c == ']') {
            return first == ']' || (is_arithmetic && last != OPERATOR)
                       ? ARITHMETIC_SUBSCRIPT
                       : TEXT_SUBSCRIPT;
        }
        bool is_blank_before = after_blank;
        after_blank = is_space(c);
        if (after_blank) {
            is_arithmetic = true;
            advance(lexer);
            continue;
        }
        bool is_name = is_name_character(c);
        if (is_name || is_one_of(c, "$\"[(#")) {
            bool follows = c == '['   ? last != OPERATOR
                           : c == '(' ? last == OPERATOR || last == NAME
                           : c == '#' ? last == OPERATOR || last == NUMBER
                                      : last == OPERATOR || !is_blank_before;
            if (!follows)
                return TEXT_SUBSCRIPT;
            is_arithmetic |= c == '[' && last == NAME;
            if (is_name || c == '#') {
                advance(lexer);
                if (last == OPERATOR) {
                    last = !is_name ? EXPANSION : is_digit(c) ? NUMBER : NAME;
                } else if (last == NUMBER && !is_digit(c)) {
                    // `16#ff`, `0xff` and `1e3`, but not the keys `7za` and
                    // `1_2`
                    if (!is_one_of(c, "#xXeE"))
                        return TEXT_SUBSCRIPT;
                    last = EXPANSION;
                }
                continue;
            }
            if (c == '$')
                advance(lexer);
            if (c == '"' && context == CTX_STRING) {
                // This quote ends the string. The bracket can close behind it
                // only in the same word, as in "$a["key"]".
                advance(lexer);
                while (lexer->lookahead != '"') {
                    if (ends_word(lexer) || ++length > LOOKAHEAD_LIMIT)
                        return UNCLOSED_SUBSCRIPT;
                    advance(lexer);
                }
                advance(lexer);
            } else if (!skip_subscript_part(lexer, &length)) {
                return UNCLOSED_SUBSCRIPT;
            }
            last = EXPANSION;
            continue;
        }
        if (!is_one_of(c, last == OPERATOR ? "+-!~" : "+-*/%<>=!&|?:^,") ||
            (c == ':' && !is_ternary)) {
            return TEXT_SUBSCRIPT;
        }
        is_ternary |= c == '?';
        advance(lexer);
        if (length == 0 && c == '-')
            is_arithmetic =
                is_digit(lexer->lookahead) || lexer->lookahead == '$';
        if (is_one_of(c, "+-*&|<>=") && lexer->lookahead == c) {
            advance(lexer);
            // `i++` is an operand, but `a--b` is not arithmetic.
            if (last != OPERATOR && is_one_of(c, "+-")) {
                if (is_name_character(lexer->lookahead) ||
                    lexer->lookahead == '$') {
                    return TEXT_SUBSCRIPT;
                }
                last = EXPANSION;
                continue;
            }
        }
        if (lexer->lookahead == '=')
            advance(lexer);
        last = OPERATOR;
    }
    return UNCLOSED_SUBSCRIPT;
}

// Before the `[` that directly follows a parameter. The token is empty, so that
// an unclosed bracket stays text.
static bool scan_subscript_start(Scanner *scanner, TSLexer *lexer) {
    lexer->mark_end(lexer);
    advance(lexer);
    Subscript subscript = read_subscript(lexer, current(scanner));
    if (subscript == UNCLOSED_SUBSCRIPT)
        return false;
    bool is_text = subscript == TEXT_SUBSCRIPT;
    enter(scanner, is_text ? CTX_SUBSCRIPT_TEXT : CTX_SUBSCRIPT);
    return finish(lexer, is_text ? SUBSCRIPT_TEXT_START : SUBSCRIPT_START);
}

/* ------------------------------ ${...} operators ---------------------------
 */

static bool finish_operator(Scanner *scanner, TSLexer *lexer,
                            enum TokenType token, Context context) {
    enter(scanner, context);
    return finish_here(lexer, token);
}

static bool scan_colon_operator(Scanner *scanner, TSLexer *lexer,
                                const bool *valid_symbols) {
    advance(lexer);
    lexer->mark_end(lexer);
    int32_t c = lexer->lookahead;
    if (valid_symbols[DEFAULT_OPERATOR]) {
        if (is_one_of(c, "-+=?")) {
            advance(lexer);
            return finish_operator(scanner, lexer, DEFAULT_OPERATOR, CTX_VALUE);
        }
        if (c == ':') {
            advance(lexer);
            if (lexer->lookahead == '=') {
                advance(lexer);
                return finish_operator(scanner, lexer, DEFAULT_OPERATOR,
                                       CTX_VALUE);
            }
        } else if (c == '#' || c == '%') {
            advance(lexer);
            return finish_operator(scanner, lexer, PATTERN_OPERATOR,
                                   CTX_PATTERN);
        } else if (c == '/') {
            advance(lexer);
            return finish_operator(scanner, lexer, SUBSTITUTE_OPERATOR,
                                   CTX_SUBSTITUTE);
        } else if (is_one_of(c, "|*^") && valid_symbols[ARRAY_OPERATOR]) {
            advance(lexer);
            if (c == '^' && lexer->lookahead == '^')
                advance(lexer);
            return finish_operator(scanner, lexer, ARRAY_OPERATOR, CTX_VALUE);
        }
    }
    if (c != ':' && valid_symbols[MODIFIER] &&
        scan_modifier(scanner, lexer, valid_symbols)) {
        return true;
    }
    if (!valid_symbols[SUBSTRING_OPERATOR])
        return false;
    if (current(scanner) != CTX_SUBSTRING)
        enter(scanner, CTX_SUBSTRING);
    return finish(lexer, SUBSTRING_OPERATOR);
}

// Between the parts of `${...}`, where only an operator or `}` can follow.
static bool scan_expansion_operator(Scanner *scanner, TSLexer *lexer,
                                    const bool *valid_symbols) {
    int32_t c = lexer->lookahead;
    if (c == '}' && valid_symbols[EXPANSION_END]) {
        advance(lexer);
        leave_through(scanner, CTX_PARAMETER);
        return finish_here(lexer, EXPANSION_END);
    }
    if (c == '/' && valid_symbols[SUBSTITUTE_SEPARATOR]) {
        advance(lexer);
        replace_context(scanner, current(scanner) == CTX_MODIFIER_SEARCH
                                     ? CTX_MODIFIER_REPLACEMENT
                                     : CTX_REPLACEMENT);
        return finish_here(lexer, SUBSTITUTE_SEPARATOR);
    }
    if (c == ':')
        return scan_colon_operator(scanner, lexer, valid_symbols);
    // Before a name, these characters are a parameter or a style.
    if (!valid_symbols[PATTERN_OPERATOR] || valid_symbols[EXPANSION_STYLE]) {
        return false;
    }
    if (c == '#' || c == '%') {
        advance(lexer);
        if (lexer->lookahead == c)
            advance(lexer);
        return finish_operator(scanner, lexer, PATTERN_OPERATOR, CTX_PATTERN);
    }
    if (c == '/') {
        advance(lexer);
        if (lexer->lookahead == '/')
            advance(lexer);
        // An anchor: `${x/#a/b}` and `${x/%a/b}`
        while (is_one_of(lexer->lookahead, "#%"))
            advance(lexer);
        return finish_operator(scanner, lexer, SUBSTITUTE_OPERATOR,
                               CTX_SUBSTITUTE);
    }
    if (is_one_of(c, "-+=?")) {
        advance(lexer);
        return finish_operator(scanner, lexer, DEFAULT_OPERATOR, CTX_VALUE);
    }
    return false;
}

/* ---------------------------------- Text ---------------------------------- */

static bool ends_subscript_pattern(TSLexer *lexer);

// Whether the text of the operand or word that `context` holds ends here. The
// caller has marked the end of the token, because this can read ahead.
// code-gauge-allow functionNcss -- keep the delimiters for each operand context in one switch
static bool ends_operand(Scanner *scanner, TSLexer *lexer, Context context) {
    int32_t c = lexer->lookahead;
    if (lexer->eof(lexer))
        return true;
    switch (context) {
    case CTX_VALUE:
        return c == '}' || is_space(c);
    case CTX_PATTERN:
    case CTX_REPLACEMENT:
        return c == '}';
    case CTX_SUBSTITUTE:
        return c == '}' || c == '/';
    case CTX_MODIFIER_SEARCH:
    case CTX_MODIFIER_REPLACEMENT:
        if (c == '}' || c == '/')
            return true;
        return !in_braces(scanner) &&
               (ends_word(lexer) || c == '"' || c == '`');
    case CTX_SUBSCRIPT_TEXT:
        return c == ']';
    case CTX_SUBSCRIPT_PATTERN:
        return ends_subscript_pattern(lexer);
    case CTX_TEST_PATTERN:
        // `a|b` is a pattern, `a || b` two conditions.
        if (c == '|') {
            advance(lexer);
            return lexer->lookahead == '|';
        }
        return is_space(c) || is_one_of(c, ")&;");
    case CTX_REGEX:
        return is_space(c) || c == ')';
    case CTX_CASE_PATTERN:
        // Inside the optional parentheses, blanks can separate the words of a
        // pattern: `(a b | c)`.
        advance_blanks(lexer);
        return lexer->eof(lexer) || is_one_of(lexer->lookahead, ")|;\r\n");
    default:
        return ends_word(lexer);
    }
}

static bool ends_subscript_pattern(TSLexer *lexer) {
    int32_t c = lexer->lookahead;
    // `(r)a,3` is a range of an array, `(I)a,*` one pattern for the keys of
    // an associative array.
    if (c == ',') {
        advance(lexer);
        if (lexer->lookahead == '-')
            advance(lexer);
        return is_name_character(lexer->lookahead) ||
               is_one_of(lexer->lookahead, "$(");
    }
    return c == ']';
}

// The construct around these operands has no end token of its own, or allows
// arithmetic after the operand.
static void end_operand(Scanner *scanner, Context context) {
    if (context >= CTX_TEST_PATTERN) {
        leave(scanner);
    } else if (context == CTX_SUBSCRIPT_PATTERN) {
        replace_context(scanner, CTX_SUBSCRIPT);
    }
}

// With the lexer at a single quote of a pattern in "${...}". Such a pattern
// ends at the first `}` or `/`, so a quote without a partner before it is text,
// as in
// "${x//'/a}". Returns false for a quoted string.
static bool scan_unpaired_quote(Scanner *scanner, TSLexer *lexer,
                                Context context) {
    advance(lexer);
    lexer->mark_end(lexer);
    bool is_plain = true;
    for (uint32_t length = 0; length < LOOKAHEAD_LIMIT; length++) {
        if (ends_operand(scanner, lexer, context)) {
            if (is_plain)
                lexer->mark_end(lexer);
            return true;
        }
        if (lexer->lookahead == '\'')
            return false;
        is_plain &= !is_one_of(lexer->lookahead, "$`\"\\");
        advance(lexer);
    }
    return false;
}

// A run of literal text in an operand. Brackets that are open where the token
// ends, at an expansion or a quote, are kept in the context stack.
static bool scan_text(Scanner *scanner, TSLexer *lexer, bool consumed) {
    Context context = root(scanner);
    bool literal_quote = single_quote_is_literal(scanner);
    // `${x/{a}/b}` replaces `{a}`, but "${x/{a}/b}" ends at the first brace.
    bool pairs_braces = context >= CTX_VALUE && context <= CTX_REPLACEMENT &&
                        !in_double_quotes(scanner);
    bool pairs_parentheses =
        context >= CTX_TEST_PATTERN || !is_operand(context);
    lexer->result_symbol = is_operand(context) ? TEXT : GLOB_GROUP;
    for (;;) {
        lexer->mark_end(lexer);
        int32_t c = lexer->lookahead;
        Context top = current(scanner);
        if (lexer->eof(lexer) || c == '"' || c == '`')
            return consumed;
        if (c == '\'' && !literal_quote) {
            bool can_be_unpaired = context == CTX_PATTERN ||
                                   context == CTX_SUBSTITUTE ||
                                   context == CTX_MODIFIER_SEARCH;
            return consumed || (can_be_unpaired && in_double_quotes(scanner) &&
                                scan_unpaired_quote(scanner, lexer, context));
        }
        if (is_group(top)) {
            if (c == '\n' && context >= CTX_TEST_PATTERN)
                return consumed;
            int32_t close = top == CTX_GROUP     ? ')'
                            : top == CTX_BRACKET ? ']'
                                                 : '}';
            if (c == close) {
                leave(scanner);
                advance(lexer);
                consumed = true;
                if (!is_operand(root(scanner)) && !is_group(current(scanner))) {
                    lexer->mark_end(lexer);
                    return true;
                }
                continue;
            }
        } else if (ends_operand(scanner, lexer, context)) {
            return consumed;
        } else if (lexer->lookahead != c) {
            consumed = true; // `ends_operand` has read it.
            continue;
        }
        if (c == '$') {
            advance(lexer);
            if (lexer->lookahead == '\'' ? !literal_quote
                                         : starts_expansion(lexer)) {
                return consumed;
            }
            consumed = true;
            continue;
        }
        advance(lexer);
        consumed = true;
        if (c == '\\') {
            if (!lexer->eof(lexer))
                advance(lexer);
        } else if ((c == '(' && pairs_parentheses) ||
                   (c == '[' && (context == CTX_SUBSCRIPT_TEXT ||
                                 context == CTX_SUBSCRIPT_PATTERN)) ||
                   (c == '{' && pairs_braces)) {
            if (scanner->contexts.size >= UINT8_MAX)
                return false;
            enter(scanner, c == '('   ? CTX_GROUP
                           : c == '[' ? CTX_BRACKET
                                      : CTX_WORD_BRACE);
        }
    }
}

// With the lexer behind the `<` of `<1-9>`, whose numbers are optional.
static bool skip_numeric_range(TSLexer *lexer) {
    advance_digits(lexer);
    if (lexer->lookahead != '-')
        return false;
    advance(lexer);
    advance_digits(lexer);
    if (lexer->lookahead != '>')
        return false;
    advance(lexer);
    return true;
}

static bool finish_escape_boundary(TSLexer *lexer, Context top);

static bool finish_word_boundary(Scanner *scanner, TSLexer *lexer) {
    Context top = current(scanner);
    int32_t c = lexer->lookahead;
    switch (c) {
    case '`':
        return finish(lexer, top == CTX_BACKQUOTE ? WORD_END : CONCAT);
    case '(':
        // `()` after a name defines a function
        advance(lexer);
        advance_blanks(lexer);
        return finish(lexer, lexer->lookahead == ')' ? WORD_END : CONCAT);
    case '<':
        // `<1-9>` is a part, unlike a redirection
        advance(lexer);
        return finish(lexer, skip_numeric_range(lexer) ? CONCAT : WORD_END);
    case '}':
        if (top != CTX_BLOCK)
            return finish(lexer, CONCAT);
        advance(lexer);
        return finish(lexer, ends_word(lexer) || lexer->lookahead == '}'
                                 ? WORD_END
                                 : CONCAT);
    case '\\':
        return finish_escape_boundary(lexer, top);
    default:
        return finish(lexer, ends_word(lexer) ? WORD_END : CONCAT);
    }
}

static bool finish_escape_boundary(TSLexer *lexer, Context top) {
    // A continued line joins the word unless a blank follows.
    advance(lexer);
    if (lexer->lookahead == '\r')
        advance(lexer);
    if (lexer->lookahead != '\n')
        return finish(lexer, CONCAT);
    advance(lexer);
    if (ends_word(lexer) || lexer->lookahead == '\\' ||
        (top == CTX_BLOCK && lexer->lookahead == '}')) {
        return finish(lexer, WORD_END);
    }
    return finish_here(lexer, CONCAT);
}

// After a part of a word or operand: whether another part follows directly.
static bool scan_boundary(Scanner *scanner, TSLexer *lexer,
                          const bool *valid_symbols) {
    Context top = current(scanner);
    int32_t c = lexer->lookahead;
    // Here an expansion is a node of its own, whatever follows it.
    bool is_single_part = top == CTX_STRING || top == CTX_HEREDOC ||
                          top == CTX_PARAMETER || is_arithmetic(top);
    lexer->mark_end(lexer);
    if (valid_symbols[SUBSCRIPT_START] && c == '[') {
        if (scan_subscript_start(scanner, lexer))
            return true;
        return finish(lexer, is_single_part ? WORD_END : CONCAT);
    }
    if (valid_symbols[MODIFIER] && c == ':' && top != CTX_SUBSTRING) {
        advance(lexer);
        if (scan_modifier(scanner, lexer, valid_symbols))
            return true;
        return finish(lexer, is_single_part ? WORD_END : CONCAT);
    }
    if (is_arithmetic(top)) {
        if (valid_symbols[ARITHMETIC_CALL_START] && c == '(') {
            advance(lexer);
            return finish_here(lexer, ARITHMETIC_CALL_START);
        }
        return finish(lexer, is_name_character(c) || is_one_of(c, "$`\"")
                                 ? CONCAT
                                 : WORD_END);
    }
    if (is_single_part)
        return finish(lexer, WORD_END);
    if (is_group(top) && top != CTX_WORD_BRACE) {
        if (!lexer->eof(lexer) && (c != '\n' || !is_operand(root(scanner)))) {
            return finish(lexer, CONCAT);
        }
        scanner->contexts.size = root_index(scanner);
        top = current(scanner);
    }
    Context context = root(scanner);
    if (is_operand(context)) {
        if (top != context)
            return finish(lexer, lexer->eof(lexer) ? WORD_END : CONCAT);
        if (!ends_operand(scanner, lexer, context))
            return finish(lexer, CONCAT);
        end_operand(scanner, context);
        return finish(lexer, WORD_END);
    }
    if (top != CTX_WORD_BRACE)
        return finish_word_boundary(scanner, lexer);
    if (!ends_word(lexer))
        return finish(lexer, CONCAT);
    finish_word_boundary(scanner, lexer);
    if (lexer->result_symbol == WORD_END)
        scanner->contexts.size = root_index(scanner);
    return true;
}

/* ---------------------------------- Words --------------------------------- */

// With the lexer at `(` in a word: a list of qualifiers or a modifier at its
// end, flags such as `(#i)`, or a group of alternatives.
static bool scan_glob_parenthesis(Scanner *scanner, TSLexer *lexer) {
    advance(lexer);
    lexer->mark_end(lexer);
    Group group = read_group(lexer, '(', ')');
    if (!group.closed || group.is_empty)
        return false;
    if (group.first == '#' && !group.has_blank && !group.has_expansion &&
        !group.has_group && !group.has_bar && group.second != 'q') {
        return finish_here(lexer, GLOB_FLAGS);
    }
    bool at_end = ends_word(lexer) || is_one_of(lexer->lookahead, "}`\"/");
    if (at_end && !group.has_bar && group.first != '(' &&
        lexer->lookahead != '/') {
        return finish_here(lexer,
                           group.first == ':' ? GLOB_MODIFIER : GLOB_QUALIFIER);
    }
    if (!group.has_expansion)
        return finish_here(lexer, GLOB_GROUP);
    enter(scanner, CTX_GROUP);
    return finish(lexer, GLOB_GROUP);
}

// A number or a letter in `{1..9}` or `{a..z}`
static bool skip_range_bound(TSLexer *lexer) {
    if (is_letter(lexer->lookahead)) {
        advance(lexer);
        return true;
    }
    if (lexer->lookahead == '-')
        advance(lexer);
    if (!is_digit(lexer->lookahead))
        return false;
    advance_digits(lexer);
    return true;
}

// With the lexer behind the name in a brace, which can be the start of a bound
static bool ends_range_bound(TSLexer *lexer, const Name *name) {
    if (name->length == 0)
        return skip_range_bound(lexer);
    return name->is_number || (name->length == 1 && is_letter(name->text[0]));
}

// With the lexer at the `}` of `{fd}>file`. Blanks can precede the operator.
static bool scan_descriptor_variable_end(TSLexer *lexer) {
    advance(lexer);
    lexer->mark_end(lexer);
    advance_blanks(lexer);
    return is_one_of(lexer->lookahead, "<>") && finish(lexer, FILE_DESCRIPTOR);
}

// With the lexer at `{`.
// code-gauge-allow functionCognitiveComplexity -- a list of independent cases
static bool scan_brace(Scanner *scanner, TSLexer *lexer,
                       const bool *valid_symbols) {
    advance(lexer);
    lexer->mark_end(lexer);
    int32_t c = lexer->lookahead;
    // Where the name of a function can stand, `{` starts a block only as a word
    // of its own: `function {a,b}_x() ...` defines `a_x` and `b_x`.
    if (valid_symbols[BLOCK_START] &&
        (valid_symbols[VARIABLE_NAME] || !valid_symbols[WORD_BRACE_START] ||
         is_space(c) || c == '}')) {
        enter(scanner, CTX_BLOCK);
        return finish(lexer, BLOCK_START);
    }
    if (!valid_symbols[WORD_BRACE_START])
        return false;
    Name name = read_name(lexer);
    if (name.length > 0 && !name.is_number && lexer->lookahead == '}') {
        return valid_symbols[FILE_DESCRIPTOR] &&
               scan_descriptor_variable_end(lexer);
    }
    if (ends_range_bound(lexer, &name) && lexer->lookahead == '.') {
        advance(lexer);
        if (lexer->lookahead == '.') {
            advance(lexer);
            if (skip_range_bound(lexer) && is_one_of(lexer->lookahead, "}.")) {
                return finish(lexer, BRACE_RANGE_START);
            }
        }
    }
    Group group = read_group(lexer, '{', '}');
    if (!group.closed || group.has_blank)
        return false;
    if (!group.has_expansion && !group.has_group)
        return group.has_comma && finish_here(lexer, GLOB_GROUP);
    enter(scanner, CTX_WORD_BRACE);
    return finish(lexer, WORD_BRACE_START);
}

static bool scan_dash_operator(TSLexer *lexer, const bool *valid_symbols);

static bool scan_test_operator(Scanner *scanner, TSLexer *lexer,
                               const bool *valid_symbols) {
    int32_t c = lexer->lookahead;
    advance(lexer);
    if (c == '-') {
        return scan_dash_operator(lexer, valid_symbols);
    }
    if (!valid_symbols[TEST_PATTERN_OPERATOR])
        return false;
    if (c == '=' && lexer->lookahead == '~') {
        advance(lexer);
        return finish_operator(scanner, lexer, TEST_PATTERN_OPERATOR, CTX_REGEX);
    }
    if (lexer->lookahead == '=') {
        advance(lexer);
    } else if (c == '!') {
        return false;
    }
    return finish_operator(scanner, lexer, TEST_PATTERN_OPERATOR,
                           CTX_TEST_PATTERN);
}

static bool scan_dash_operator(TSLexer *lexer, const bool *valid_symbols) {
    Name name = read_name(lexer);
    if (name.length == 0 || !ends_word(lexer))
        return false;
    lexer->mark_end(lexer);
    if (valid_symbols[TEST_LOGICAL_OPERATOR] &&
        (name_equals(&name, "a") || name_equals(&name, "o"))) {
        return finish(lexer, TEST_LOGICAL_OPERATOR);
    }
    // `-eq ((a + 1))`
    advance_blanks(lexer);
    if (valid_symbols[TEST_ARITHMETIC_OPERATOR] &&
        lexer->lookahead == '(') {
        advance(lexer);
        if (scan_double_parenthesis(lexer))
            return finish(lexer, TEST_ARITHMETIC_OPERATOR);
    }
    return finish(lexer, TEST_OPERATOR);
}

static bool scan_string_start(Scanner *scanner, TSLexer *lexer) {
    advance(lexer);
    enter(scanner, CTX_STRING);
    return finish_here(lexer, STRING_START);
}

static bool scan_backquote_start(Scanner *scanner, TSLexer *lexer) {
    advance(lexer);
    enter(scanner, CTX_BACKQUOTE);
    return finish_here(lexer, BACKQUOTE_START);
}

static bool scan_operand(Scanner *scanner, TSLexer *lexer,
                         const bool *valid_symbols) {
    Context context = root(scanner);
    if (!is_group(current(scanner)) &&
        (context == CTX_VALUE || context >= CTX_TEST_PATTERN) &&
        !skip_blanks(lexer, valid_symbols)) {
        lexer->result_symbol = TEXT;
        if (!lexer->eof(lexer))
            advance(lexer);
        return scan_text(scanner, lexer, true);
    }
    lexer->mark_end(lexer);
    int32_t c = lexer->lookahead;
    if (valid_symbols[WORD_END] && ends_operand(scanner, lexer, context)) {
        end_operand(scanner, context);
        return finish(lexer, WORD_END);
    }
    switch (c) {
    case '"':
        return scan_string_start(scanner, lexer);
    case '`':
        return scan_backquote_start(scanner, lexer);
    case '$':
        if (scan_dollar(scanner, lexer, valid_symbols))
            return true;
        if (lexer->lookahead == '\'' && !single_quote_is_literal(scanner)) {
            return false;
        }
        return scan_text(scanner, lexer, true);
    default:
        return scan_text(scanner, lexer, false);
    }
}

static bool scan_character_code(TSLexer *lexer);

// code-gauge-allow functionNcss -- the cases pair each arithmetic token with its scanner action
// code-gauge-allow functionCognitiveComplexity -- each case checks a different valid symbol before consuming input
static bool scan_arithmetic(Scanner *scanner, TSLexer *lexer,
                            const bool *valid_symbols) {
    skip_spaces(lexer);
    if (!skip_blanks(lexer, valid_symbols))
        return false;
    int32_t c = lexer->lookahead;
    lexer->mark_end(lexer);
    if (valid_symbols[ARITHMETIC_END] &&
        (lexer->eof(lexer) || is_one_of(c, ")];},:"))) {
        return finish(lexer, ARITHMETIC_END);
    }
    switch (c) {
    case ')':
        if (!valid_symbols[ARITHMETIC_CLOSE])
            return false;
        advance(lexer);
        if (lexer->lookahead != ')')
            return false;
        advance(lexer);
        leave_through(scanner, CTX_ARITHMETIC);
        return finish_here(lexer, ARITHMETIC_CLOSE);
    case ']':
        if (!valid_symbols[SUBSCRIPT_END])
            return false;
        advance(lexer);
        leave_through(scanner, CTX_SUBSCRIPT);
        return finish_here(lexer, SUBSCRIPT_END);
    case '*':
    case '@':
        if (!valid_symbols[ARRAY_STAR])
            return false;
        advance(lexer);
        return finish_here(lexer, c == '*' ? ARRAY_STAR : ARRAY_AT);
    case '(':
        return valid_symbols[SUBSCRIPT_FLAGS] &&
               scan_subscript_flags(scanner, lexer, valid_symbols);
    case '#':
        return valid_symbols[CHARACTER_CODE] && scan_character_code(lexer);
    case '"':
        return valid_symbols[STRING_START] && scan_string_start(scanner, lexer);
    case '`':
        return valid_symbols[BACKQUOTE_START] &&
               scan_backquote_start(scanner, lexer);
    case '$':
        return valid_symbols[DOLLAR] &&
               scan_dollar(scanner, lexer, valid_symbols);
    default:
        return false;
    }
}

static bool scan_character_code(TSLexer *lexer) {
    advance(lexer);
    // `##a` is the code of a character, `#name` the code of the first
    // character of a parameter, and `#` the number of arguments.
    if (lexer->lookahead == '#') {
        advance(lexer);
        if (lexer->lookahead == '\\')
            advance(lexer);
        if (lexer->lookahead != '$' && !lexer->eof(lexer))
            advance(lexer);
    } else {
        advance_name(lexer);
    }
    return finish_here(lexer, CHARACTER_CODE);
}

static bool scan_word_or_statement(Scanner *scanner, TSLexer *lexer,
                                   const bool *valid_symbols) {
    if (!skip_blanks(lexer, valid_symbols)) {
        if (starts_short_body(valid_symbols)) {
            return finish(lexer, SHORT_BODY_START);
        }
        if (!valid_symbols[CASE_PATTERN_START])
            return false;
        enter(scanner, CTX_CASE_PATTERN);
        return finish(lexer, CASE_PATTERN_START);
    }
    int32_t c = lexer->lookahead;
    lexer->mark_end(lexer);
    if (valid_symbols[CASE_PATTERN_START]) {
        return scan_case_item(scanner, lexer, valid_symbols);
    }
    Context top = current(scanner);
    if (valid_symbols[NEWLINE] && scan_newline(scanner, lexer, valid_symbols)) {
        return true;
    }
    if (starts_short_body(valid_symbols) && !is_name_character(c) &&
        !is_one_of(c, ";&|<>#")) {
        return finish(lexer, SHORT_BODY_START);
    }
    switch (c) {
    case ';':
        if (!valid_symbols[NEWLINE])
            return false;
        advance(lexer);
        return is_one_of(lexer->lookahead, ";&|") && finish(lexer, NEWLINE);
    case ')':
        if (!valid_symbols[COMMAND_END])
            return false;
        advance(lexer);
        leave_through(scanner, CTX_COMMAND);
        return finish_here(lexer, COMMAND_END);
    case '}':
        if (valid_symbols[BLOCK_END] && top == CTX_BLOCK) {
            return scan_block_end(scanner, lexer, valid_symbols);
        }
        if (valid_symbols[WORD_BRACE_END] && top == CTX_WORD_BRACE) {
            advance(lexer);
            leave(scanner);
            return finish_here(lexer, WORD_BRACE_END);
        }
        return false;
    case '{':
        return scan_brace(scanner, lexer, valid_symbols);
    case '`':
        if (top == CTX_BACKQUOTE && valid_symbols[BACKQUOTE_END]) {
            advance(lexer);
            leave(scanner);
            return finish_here(lexer, BACKQUOTE_END);
        }
        return valid_symbols[BACKQUOTE_START] &&
               scan_backquote_start(scanner, lexer);
    case '"':
        return valid_symbols[STRING_START] && scan_string_start(scanner, lexer);
    case '$':
        return valid_symbols[EXPANSION_START] &&
               scan_dollar(scanner, lexer, valid_symbols);
    case '(':
        if (valid_symbols[ARITHMETIC_COMMAND_START]) {
            advance(lexer);
            if (!scan_double_parenthesis(lexer))
                return false;
            enter(scanner, CTX_ARITHMETIC);
            return finish(lexer, ARITHMETIC_COMMAND_START);
        }
        // A parenthesis opens a list or a condition where one can start.
        return valid_symbols[GLOB_GROUP] && !valid_symbols[EMPTY_VALUE] &&
               (!valid_symbols[TEST_OPERATOR] ||
                valid_symbols[TEST_PATTERN_OPERATOR]) &&
               scan_glob_parenthesis(scanner, lexer);
    case '<':
    case '>':
    case '=':
        if (c == '=' && valid_symbols[TEST_PATTERN_OPERATOR])
            break;
        if (!valid_symbols[PROCESS_START])
            return false;
        advance(lexer);
        if (lexer->lookahead == '(') {
            advance(lexer);
            enter(scanner, CTX_COMMAND);
            return finish_here(lexer, PROCESS_START);
        }
        return c == '<' && valid_symbols[GLOB_GROUP] &&
               skip_numeric_range(lexer) && finish_here(lexer, GLOB_GROUP);
    default:
        break;
    }
    if ((valid_symbols[TEST_OPERATOR] ||
         valid_symbols[TEST_LOGICAL_OPERATOR]) &&
        is_one_of(c, "-=!")) {
        return scan_test_operator(scanner, lexer, valid_symbols);
    }
    if ((is_name_character(c) || is_one_of(c, FUNCTION_NAME_PUNCTUATION)) &&
        (valid_symbols[VARIABLE_NAME] || valid_symbols[FILE_DESCRIPTOR] ||
         valid_symbols[NEWLINE])) {
        return scan_name(lexer, valid_symbols);
    }
    return false;
}

static bool scan_quoted_part(Scanner *scanner, TSLexer *lexer,
                             const bool *valid_symbols) {
    int32_t c = lexer->lookahead;
    switch (c) {
    case '"':
        if (valid_symbols[STRING_END]) {
            advance(lexer);
            leave(scanner);
            return finish_here(lexer, STRING_END);
        }
        return valid_symbols[STRING_START] && scan_string_start(scanner, lexer);
    case '`':
        return valid_symbols[BACKQUOTE_START] &&
               scan_backquote_start(scanner, lexer);
    case '$':
        return scan_dollar(scanner, lexer, valid_symbols);
    default:
        return false;
    }
}

static bool scan(Scanner *scanner, TSLexer *lexer, const bool *valid_symbols) {
    if (valid_symbols[ERROR_RECOVERY])
        return false;
    // After an error, a construct that never ended can still be open.
    if (valid_symbols[NEWLINE]) {
        while (!holds_statements(current(scanner)))
            leave(scanner);
    }
    Context top = current(scanner);
    if (valid_symbols[WORD_END] && !valid_symbols[TEXT]) {
        return scan_boundary(scanner, lexer, valid_symbols);
    }
    if (valid_symbols[HEREDOC_DELIMITER] ||
        valid_symbols[INDENTED_HEREDOC_DELIMITER]) {
        return scan_heredoc_delimiter(
            scanner, lexer, valid_symbols[INDENTED_HEREDOC_DELIMITER]);
    }
    if (scanner->heredocs.size > 0) {
        Heredoc *active = find_heredoc(scanner, true);
        if (active && valid_symbols[HEREDOC_CONTENT]) {
            return scan_heredoc_content(scanner, lexer, valid_symbols, active);
        }
        if (valid_symbols[HEREDOC_BODY_START] && holds_statements(top) &&
            scan_heredoc_body_start(scanner, lexer)) {
            return true;
        }
    }
    if (top == CTX_PARAMETER) {
        while (lexer->lookahead == '\\') {
            skip(lexer);
            if (lexer->lookahead != '\n')
                return false;
            skip(lexer);
        }
    }
    int32_t c = lexer->lookahead;
    if (valid_symbols[EMPTY_VALUE]) {
        if ((ends_word(lexer) && !is_one_of(c, "(<>")) ||
            (c == '}' && top == CTX_BLOCK) ||
            (c == '`' && top == CTX_BACKQUOTE)) {
            return finish_here(lexer, EMPTY_VALUE);
        }
    }
    if (valid_symbols[MODIFIER_SUBSTITUTE_END] &&
        !(valid_symbols[SUBSTITUTE_SEPARATOR] && c == '/')) {
        if (c == '/')
            advance(lexer);
        leave(scanner);
        return finish_here(lexer, MODIFIER_SUBSTITUTE_END);
    }
    if (valid_symbols[EXPANSION_STYLE] && is_one_of(c, "#=~^+")) {
        return scan_expansion_style(scanner, lexer);
    }
    if (valid_symbols[SUBSCRIPT_START] && c == '[') {
        return scan_subscript_start(scanner, lexer);
    }
    if (is_operand(root(scanner)) && valid_symbols[TEXT] &&
        !(c == '}' && valid_symbols[EXPANSION_END])) {
        // Blanks can precede the end of a value: `${x:- }`
        if (root(scanner) == CTX_VALUE && valid_symbols[EXPANSION_END]) {
            if (!skip_blanks(lexer, valid_symbols)) {
                if (!lexer->eof(lexer))
                    advance(lexer);
                return scan_text(scanner, lexer, true);
            }
            if (lexer->lookahead == '}') {
                return scan_expansion_operator(scanner, lexer, valid_symbols);
            }
        }
        return scan_operand(scanner, lexer, valid_symbols);
    }
    if (valid_symbols[EXPANSION_END] || valid_symbols[SUBSTITUTE_SEPARATOR] ||
        valid_symbols[SUBSTRING_OPERATOR] || valid_symbols[DEFAULT_OPERATOR]) {
        if (top == CTX_SUBSTRING) {
            skip_spaces(lexer);
        }
        if (scan_expansion_operator(scanner, lexer, valid_symbols))
            return true;
        if (lexer->lookahead != c || is_one_of(c, "}/:%"))
            return false;
    }
    if (c == ']' && valid_symbols[SUBSCRIPT_END]) {
        advance(lexer);
        leave(scanner);
        return finish_here(lexer, SUBSCRIPT_END);
    }
    if (top == CTX_STRING || top == CTX_PARAMETER)
        return scan_quoted_part(scanner, lexer, valid_symbols);
    if (top == CTX_GROUP && valid_symbols[GLOB_GROUP] &&
        !is_one_of(c, "$\"'`")) {
        return scan_text(scanner, lexer, false);
    }
    if (is_arithmetic(top)) {
        return scan_arithmetic(scanner, lexer, valid_symbols);
    }
    return scan_word_or_statement(scanner, lexer, valid_symbols);
}

/* ------------------------------- Interface -------------------------------- */

static void clear(Scanner *scanner) {
    for (uint32_t i = 0; i < scanner->heredocs.size; i++) {
        array_delete(&array_get(&scanner->heredocs, i)->delimiter);
    }
    array_clear(&scanner->heredocs);
    array_clear(&scanner->contexts);
    scanner->at_heredoc_line_start = false;
}

void *tree_sitter_zsh_external_scanner_create(void) {
    return ts_calloc(1, sizeof(Scanner));
}

void tree_sitter_zsh_external_scanner_destroy(void *payload) {
    Scanner *scanner = payload;
    clear(scanner);
    array_delete(&scanner->heredocs);
    array_delete(&scanner->contexts);
    ts_free(scanner);
}

bool tree_sitter_zsh_external_scanner_scan(void *payload, TSLexer *lexer,
                                           const bool *valid_symbols) {
    Scanner *scanner = payload;
    return scanner->contexts.size < UINT8_MAX - 1 &&
           scan(scanner, lexer, valid_symbols);
}

// Contexts fit below the high bit. Only here-documents need a header.
enum { HEREDOC_HEADER = 0x80 };

unsigned tree_sitter_zsh_external_scanner_serialize(void *payload,
                                                    char *buffer) {
    Scanner *scanner = payload;
    unsigned size = 0;
    if (scanner->heredocs.size) {
        buffer[size++] = (char)(HEREDOC_HEADER | scanner->at_heredoc_line_start);
        buffer[size++] = (char)scanner->contexts.size;
    }
    if (scanner->contexts.size) {
        memcpy(buffer + size, scanner->contexts.contents,
               scanner->contexts.size);
        size += scanner->contexts.size;
    }
    for (uint32_t i = 0; i < scanner->heredocs.size; i++) {
        Heredoc *heredoc = array_get(&scanner->heredocs, i);
        uint32_t length = heredoc->delimiter.size;
        if (size + 3 + length > TREE_SITTER_SERIALIZATION_BUFFER_SIZE)
            break;
        buffer[size++] = (char)(heredoc->is_raw | heredoc->started << 1 |
                                heredoc->allows_indent << 2);
        buffer[size++] = (char)(length & 0xff);
        buffer[size++] = (char)(length >> 8);
        if (length)
            memcpy(buffer + size, heredoc->delimiter.contents, length);
        size += length;
    }
    return size;
}

void tree_sitter_zsh_external_scanner_deserialize(void *payload,
                                                  const char *buffer,
                                                  unsigned length) {
    Scanner *scanner = payload;
    clear(scanner);
    if (length == 0)
        return;
    unsigned size = 0;
    uint32_t count = length;
    if ((uint8_t)buffer[0] & HEREDOC_HEADER) {
        scanner->at_heredoc_line_start = buffer[size++] & 1;
        count = (uint8_t)buffer[size++];
    }
    if (count) {
        array_reserve(&scanner->contexts, count);
        memcpy(scanner->contexts.contents, buffer + size, count);
        scanner->contexts.size = count;
        size += count;
    }
    while (size < length) {
        uint8_t flags = (uint8_t)buffer[size++];
        Heredoc heredoc = {.is_raw = flags & 1,
                           .started = flags & 2,
                           .allows_indent = flags & 4};
        uint32_t delimiter_length = (uint8_t)buffer[size++];
        delimiter_length |= (uint32_t)(uint8_t)buffer[size++] << 8;
        array_init(&heredoc.delimiter);
        if (delimiter_length) {
            array_reserve(&heredoc.delimiter, delimiter_length);
            memcpy(heredoc.delimiter.contents, buffer + size, delimiter_length);
            heredoc.delimiter.size = delimiter_length;
        }
        size += delimiter_length;
        array_push(&scanner->heredocs, heredoc);
    }
}
