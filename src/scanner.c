#include "tree_sitter/array.h"
#include "tree_sitter/parser.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <wctype.h>

enum TokenType {
    HEREDOC_START,
    SIMPLE_HEREDOC_BODY,
    HEREDOC_BODY_BEGINNING,
    HEREDOC_CONTENT,
    HEREDOC_END,
    FILE_DESCRIPTOR,
    EMPTY_VALUE,
    CONCAT,
    CONCAT_REGEX,
    VARIABLE_NAME,
    SIMPLE_VARIABLE_NAME,
    SPECIAL_VARIABLE_NAME,
    TEST_OPERATOR,
    REGEX,
    REGEX_NO_SLASH,
    REGEX_NO_SPACE,
    EXPANSION_WORD,
    EXTGLOB_PATTERN,
    RAW_DOLLAR,       // Consumes spaces, only if $ alone for strings / commands
    BARE_DOLLAR,      // Consumes spaces
    PEEK_BARE_DOLLAR, // Just determines if immediate $ is present
    BRACE_START,
    BRACE_EXPR_START,
    IMMEDIATE_DOUBLE_HASH,
    ARRAY_STAR_TOKEN,
    ARRAY_AT_TOKEN,
    CLOSING_BRACE,
    CLOSING_BRACKET,
    CLOSING_PAREN,
    CLOSING_DOUBLE_PAREN,
    HEREDOC_ARROW,
    HEREDOC_ARROW_DASH,
    HERESTRING,
    HASH_PATTERN,         // #pattern
    DOUBLE_HASH_PATTERN,  // ##pattern
    ENTER_PATTERN,        // implicit / etc
    PATTERN_START,        // After pattern operators, before pattern content
    PATTERN_SUFFIX_START, // After # operators, before pattern content
    NEWLINE,
    OPENING_PAREN,
    DOUBLE_OPENING_PAREN,
    OPENING_BRACKET,
    TEST_COMMAND_START,  // [[
    ESCAPED_OPEN_PAREN,  // \(
    ESCAPED_CLOSE_PAREN, // \)
    TEST_COMMAND_END,    // ]]
    ESAC,
    ZSH_EXTENDED_GLOB_FLAGS,
    DOUBLE_QUOTE,
    SINGLE_QUOTE,
    BACKTICK,
    SUBSCRIPT_FLAGS,         // (w) (s:,:) (n:2:) - arithmetic index follows
    SUBSCRIPT_PATTERN_FLAGS, // (i) (Ie) (r) ... - pattern index follows
    SUBSCRIPT_PATTERN_WORD,  // plain piece of a pattern index: -- pattern
    SUBSCRIPT_PATTERN_GLOB,  // glob piece of a pattern index: foo_* [bf]*
    DEFAULT_WORD,            // ${X:-(none)} ${X:-<unset>}: literal ( < > ...
    TEST_PATTERN_WORD,       // [[ $x = -- ]]: plain pattern piece
    TEST_PATTERN_GLOB,       // [[ $x = (a|b)* ]]: glob pattern piece
    ARITHMETIC_WORD,         // identifier inside (( )) / $(( ))
    ARITHMETIC_CHAR_CODE,    // ##a / #name inside (( ))
    LITERAL_DOLLAR,          // a '$' that starts no expansion: "%B$%b" echo $;
    SUBST_END,               // zero-width end of $x:s/a/b with no closing '/'
    FUNCTION_NAME,  // zinit::setup() :helper(): a name read whole before ()
    MODIFIER_OTHER, // :fs#a#b# :F:2:s/a/b/ :s#a#b#: a modifier read whole
    BRACE_ELSE,     // `} else` of a short if, one token
    BRACE_ELIF,     // `} elif` of a short if, one token
    FUNCTION_PARENS, // the () after a function name: a_${b}() a"$1"()
    IN_AFTER_NEWLINE, // for a b<newline>in x y: `in` after line breaks
    SUBSCRIPT_KEY,    // $a[CONTAINER ID] a[keycap_#]=x $a[@b.c]: a key read whole
    TERNARY_COLON,    // (( a ? 1:total )): not the modifier `:t`
    PRIVATE,          // private a b=1: not the call of a function `private`
    ERROR_RECOVERY,
};

typedef Array(char) String;

// Context types for nested expansion tracking
typedef enum {
    CTX_NONE = 0,
    CTX_PARAMETER = 1,       // ${...}
    CTX_ARITHMETIC = 2,      // $((...))
    CTX_COMMAND = 3,         // $(...)
    CTX_TEST = 4,            // [[ ... ]]
    CTX_BRACE_EXPANSION = 5, // {a..b} and {a..b..c}
    CTX_PARAMETER_PATTERN_SUFFIX =
        6, // ${var%pattern} and ${var#pattern} - suffix/prefix removal
    CTX_PARAMETER_PATTERN_SUBSTITUTE =
        7,                   // ${var/pattern/replacement} - substitution
    CTX_STRING = 8,          // "..." string context
    CTX_COMPOUND = 9,        // "{ x; y; z; }"
    CTX_BACKTICK = 10,       // `a b c`
    CTX_RAW_STRING = 11,     // '...' string context
    CTX_SUBSCRIPT = 12,      // a[...] subscript (not an arithmetic expression)
    CTX_MODIFIER_SUBST = 13, // $x:s/a/b/ outside ${...}, until SUBST_END
    CTX_SUBSCRIPT_KEY = 14,  // a[...] subscript before its SUBSCRIPT_KEY
} context_type_t;

typedef struct {
    bool is_raw;
    bool started;
    bool allows_indent;
    String delimiter;
} Heredoc;

#define heredoc_new()                                                          \
    {                                                                          \
        .is_raw = false,                                                       \
        .started = false,                                                      \
        .allows_indent = false,                                                \
        .delimiter = array_new(),                                              \
    };

typedef struct {
    uint8_t last_glob_paren_depth;
    uint8_t test_pattern_depth; // open '(' groups in a [[ x = pattern ]]
    bool after_case_opener;     // just emitted a case item's optional '('
    bool ext_was_in_double_quote;
    bool ext_saw_outside_quote;
    Array(uint8_t) context_stack;
    bool just_returned_variable_name;
    uint16_t variable_name_col;     // ... and the column where that token ended
    bool just_returned_bare_dollar;
    bool just_exited_string;        // Track if we just exited a string context
    bool saw_pipe_in_case; // Track if | was seen in current case arm pattern
    Array(Heredoc) heredocs;
} Scanner;

static inline void advance(TSLexer *lexer) { lexer->advance(lexer, false); }

static inline context_type_t get_current_context(Scanner *scanner) {
    if (scanner->context_stack.size == 0) {
        return CTX_NONE;
    }
    return *array_back(&scanner->context_stack);
}

static inline bool in_parameter_expansion(Scanner *scanner) {
    context_type_t ctx = get_current_context(scanner);
    return ctx == CTX_PARAMETER || ctx == CTX_PARAMETER_PATTERN_SUFFIX ||
           ctx == CTX_PARAMETER_PATTERN_SUBSTITUTE;
}

static inline bool should_stop_at_pattern_slash(Scanner *scanner) {
    context_type_t ctx = get_current_context(scanner);
    return ctx == CTX_PARAMETER_PATTERN_SUBSTITUTE;
}

static inline void enter_context(Scanner *scanner, context_type_t context) {
    array_push(&scanner->context_stack, context);
}

static inline void exit_context(Scanner *scanner) {
    if (scanner->context_stack.size) {
        array_pop(&scanner->context_stack);
    }
}

static inline void exit_context_through(Scanner *scanner, context_type_t ctx) {
    for (uint32_t i = scanner->context_stack.size; i > 0; i--) {
        if (*array_get(&scanner->context_stack, i - 1) == ctx) {
            scanner->context_stack.size = i - 1;
            return;
        }
    }
    exit_context(scanner);
}

// Skip blanks, and newlines too where a newline is just whitespace (inside an
// array or other list where NEWLINE isn't valid). Openers/closers that start
// a line, as in a multi-line array, otherwise reach only the internal lexer
// (the newline is an extra) and their context push/pop is lost.
static inline void skip_ws_maybe_nl(TSLexer *lexer, const bool *valid_symbols) {
    for (;;) {
        int32_t c = lexer->lookahead;
        if (c == ' ' || c == '\t' || c == '\r') {
            lexer->advance(lexer, true);
        } else if (c == '\n' && !valid_symbols[NEWLINE]) {
            lexer->advance(lexer, true);
        } else {
            break;
        }
    }
}

static inline bool in_pattern_context(Scanner *scanner) {
    context_type_t ctx = get_current_context(scanner);
    return ctx == CTX_PARAMETER_PATTERN_SUFFIX ||
           ctx == CTX_PARAMETER_PATTERN_SUBSTITUTE || ctx == CTX_MODIFIER_SUBST;
}

static inline void skip(TSLexer *lexer) { lexer->advance(lexer, true); }

static inline void skip_ws(TSLexer *lexer) {
    while (iswspace(lexer->lookahead) && lexer->lookahead != '\n' &&
           !lexer->eof(lexer)) {
        skip(lexer);
    }
}
static inline void skip_wsnl(TSLexer *lexer) {
    while (iswspace(lexer->lookahead) && !lexer->eof(lexer)) {
        skip(lexer);
    }
}

// Like skip_wsnl but also skips backslash-newline continuations (\ at end of
// line)
static inline void skip_wsnl_continuation(TSLexer *lexer) {
    for (;;) {
        while (iswspace(lexer->lookahead) && !lexer->eof(lexer)) {
            skip(lexer);
        }
        if (lexer->lookahead == '\\') {
            // Peek: consume \ then check if next char is \n
            skip(lexer);
            if (lexer->lookahead == '\n' || lexer->lookahead == '\r') {
                // backslash-newline continuation: skip the newline too
                skip(lexer);
            } else {
                // Not a continuation — we consumed \ but it wasn't \<newline>
                // This shouldn't happen in well-formed zsh but stop here
                break;
            }
        } else {
            break;
        }
    }
}

static inline bool in_error_recovery(const bool *valid_symbols) {
    return valid_symbols[ERROR_RECOVERY];
}

static inline bool is_plain_modifier_letter(int32_t c) {
    return c == 'a' || c == 'A' || c == 'c' || c == 'e' || c == 'h' ||
           c == 'l' || c == 'p' || c == 'P' || c == 'q' || c == 'Q' ||
           c == 'r' || c == 't' || c == 'u' || c == 'x' || c == '&';
}

static inline bool is_modifier_letter(int32_t c) {
    return is_plain_modifier_letter(c) || c == 's' || c == 'g';
}

// ${x:F[2]h}: a bracket is closed by its counterpart (but not in `s[a[b[`)
static inline int32_t closing_delimiter(int32_t open) {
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

// Read text up to an unescaped delimiter d (consumed), stopping at the end
// of the word. True if d was found.
static bool scan_to_delimiter(TSLexer *lexer, int32_t d) {
    while (!lexer->eof(lexer) && lexer->lookahead != d &&
           lexer->lookahead != '\n' && lexer->lookahead != '}') {
        if (lexer->lookahead == '\\') {
            lexer->advance(lexer, false);
            if (lexer->eof(lexer)) {
                return false;
            }
        }
        lexer->advance(lexer, false);
    }
    if (lexer->lookahead != d) {
        return false;
    }
    lexer->advance(lexer, false);
    return true;
}

// The rest of a modifier the grammar's tokens can't express, the lexer
// just past its ':' (the caller marked the end before the ':'):
//   :f<modifier>  :F<d>n<d><modifier>  (repeat the next modifier)
//   :s<d>pat<d>rep[<d>] / :gs<d>... with a delimiter other than '/'
// After :f / :F the modifier may be any of these, :s/../../ included. On a
// match the whole modifier is marked as one MODIFIER_OTHER token. On no
// match the caller goes on, with the lexer possibly moved.
// code-gauge-allow functionNcss -- The optional repetition and substitution share a delimiter and a single token boundary.
// code-gauge-allow functionCognitiveComplexity -- The optional repetition and substitution share a delimiter and a single token boundary.
static bool scan_modifier_other(TSLexer *lexer) {
    bool repeat = false;
    if (lexer->lookahead == 'f') {
        lexer->advance(lexer, false);
        repeat = true;
    } else if (lexer->lookahead == 'F') {
        lexer->advance(lexer, false);
        int32_t d = lexer->lookahead;
        if (lexer->eof(lexer) || iswalnum(d) || iswspace(d)) {
            return false;
        }
        lexer->advance(lexer, false);
        if (!scan_to_delimiter(lexer, closing_delimiter(d))) {
            return false;
        }
        repeat = true;
    }
    if (repeat && is_plain_modifier_letter(lexer->lookahead)) {
        lexer->advance(lexer, false);
        while (iswdigit(lexer->lookahead)) {
            lexer->advance(lexer, false);
        }
        lexer->mark_end(lexer);
        lexer->result_symbol = MODIFIER_OTHER;
        return true;
    }
    if (lexer->lookahead == 'g') {
        lexer->advance(lexer, false);
    }
    if (lexer->lookahead != 's') {
        return false;
    }
    lexer->advance(lexer, false);
    int32_t d = lexer->lookahead;
    if (lexer->eof(lexer) || iswalnum(d) || iswspace(d) || d == '}' ||
        (d == '/' && !repeat)) {
        return false; // :s/../../ alone is the grammar's own token
    }
    lexer->advance(lexer, false);
    if (!scan_to_delimiter(lexer, d)) {
        return false;
    }
    // The replacement runs to the next delimiter, or the end of the word.
    while (!lexer->eof(lexer) && lexer->lookahead != d &&
           !iswspace(lexer->lookahead) && lexer->lookahead != '}' &&
           lexer->lookahead != '"') {
        if (lexer->lookahead == '\\') {
            lexer->advance(lexer, false);
        }
        lexer->advance(lexer, false);
    }
    if (lexer->lookahead == d) {
        lexer->advance(lexer, false);
    }
    lexer->mark_end(lexer);
    lexer->result_symbol = MODIFIER_OTHER;
    return true;
}

#define PRIVATE_LENGTH 7

// The number of characters of `private` read so far, or more once they differ
static inline uint32_t match_private(uint32_t matched, int32_t c) {
    return matched < PRIVATE_LENGTH && c == "private"[matched]
               ? matched + 1
               : PRIVATE_LENGTH + 1;
}

// Zsh reserves `private` only after a script has loaded `zsh/param/private`, so
// it can also be the name of a function. The scanner cannot see the module and
// goes by the syntax: a declaration if options and names follow, up to the
// first assignment or the end of the command.
static bool scan_private(TSLexer *lexer) {
    lexer->mark_end(lexer);
    lexer->result_symbol = PRIVATE;
    bool has_name = false;
    while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
        do {
            advance(lexer);
        } while (lexer->lookahead == ' ' || lexer->lookahead == '\t');
        bool is_option = !has_name && (lexer->lookahead == '-' ||
                                       lexer->lookahead == '+');
        if (is_option) {
            advance(lexer);
        } else if (iswalpha(lexer->lookahead) || lexer->lookahead == '_') {
            has_name = true;
        } else {
            break;
        }
        while (iswalnum(lexer->lookahead) || lexer->lookahead == '_') {
            advance(lexer);
        }
        if (!is_option && (lexer->lookahead == '=' ||
                           lexer->lookahead == '+' ||
                           lexer->lookahead == '[')) {
            return true;
        }
    }
    switch (lexer->lookahead) {
        case '\n':
        case '\r':
        case ';':
        case '&':
        case '|':
        case ')':
        case '}':
        case '`':
        case '#':
            return has_name;
        default:
            return has_name && lexer->eof(lexer);
    }
}

// A function name with ':' in it, read whole (zinit::setup, :helper,
// _whois:whois.nic.ad.jp, plugin-template::main). Without the `function`
// keyword an assignment or a command could stand there, so '()' must follow.
// A quote, expansion or brace that continues the name leaves it to the
// grammar's concatenation.
static bool scan_function_name(TSLexer *lexer, const bool *valid_symbols) {
    bool saw_colon = false;
    for (;;) {
        int32_t c = lexer->lookahead;
        if (lexer->eof(lexer) || iswspace(c) || c == '(' || c == ')' ||
            c == '<' || c == '>' || c == ';' || c == '&' || c == '|') {
            break;
        }
        if (c == '\'' || c == '"' || c == '`' || c == '$' || c == '\\' ||
            c == '{' || c == '}' || c == '[' || c == ']') {
            return false;
        }
        saw_colon = saw_colon || c == ':';
        advance(lexer);
    }
    if (!saw_colon) {
        return false;
    }
    lexer->mark_end(lexer);
    lexer->result_symbol = FUNCTION_NAME;
    if (!valid_symbols[VARIABLE_NAME]) {
        return true;
    }
    while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
        advance(lexer);
    }
    if (lexer->lookahead != '(') {
        return false;
    }
    advance(lexer);
    while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
        advance(lexer);
    }
    return lexer->lookahead == ')';
}

// Note that a name token ends here (the lexer is at its end). The flag
// keeps $x[1] / $x:h / ${x#p} apart, and only holds while the next scan
// starts right where the name ended: tokens the internal lexer produces in
// between can't clear it (`zformat ... $h s:"$x"`), so the column tells.
static inline void note_variable_name(Scanner *scanner, TSLexer *lexer) {
    uint32_t col = lexer->get_column(lexer);
    scanner->just_returned_variable_name = true;
    scanner->variable_name_col = col > 0xffff ? 0xffff : (uint16_t)col;
}

static inline void reset_string(String *string) {
    if (string->size > 0) {
        memset(string->contents, 0, string->size);
        array_clear(string);
    }
}

static inline void reset_heredoc(Heredoc *heredoc) {
    heredoc->is_raw = false;
    heredoc->started = false;
    heredoc->allows_indent = false;
    reset_string(&heredoc->delimiter);
}

static void trim_heredocs(Scanner *scanner, uint32_t count) {
    while (scanner->heredocs.size > count) {
        Heredoc heredoc = array_pop(&scanner->heredocs);
        array_delete(&heredoc.delimiter);
    }
}

static inline void reset(Scanner *scanner) {
    scanner->last_glob_paren_depth = 0;
    scanner->test_pattern_depth = 0;
    scanner->after_case_opener = false;
    scanner->ext_was_in_double_quote = false;
    scanner->ext_saw_outside_quote = false;
    scanner->context_stack.size = 0;
    scanner->just_returned_variable_name = false;
    scanner->variable_name_col = 0;
    scanner->just_returned_bare_dollar = false;
    scanner->just_exited_string = false;
    scanner->saw_pipe_in_case = false;
    trim_heredocs(scanner, 0);
}

// code-gauge-allow functionNcss -- The header and variable-length payload must follow the same order as deserialize.
static unsigned serialize(Scanner *scanner, char *buffer) {
    uint32_t size = 0;

    _Static_assert(13 + UINT8_MAX <= TREE_SITTER_SERIALIZATION_BUFFER_SIZE,
                   "scanner header and context stack must fit");
    if (scanner->context_stack.size > UINT8_MAX ||
        scanner->heredocs.size > UINT8_MAX) {
        return 0;
    }

    buffer[size++] = (char)scanner->last_glob_paren_depth;
    buffer[size++] = (char)scanner->ext_was_in_double_quote;
    buffer[size++] = (char)scanner->ext_saw_outside_quote;
    buffer[size++] = (char)scanner->context_stack.size;
    buffer[size++] = (char)scanner->heredocs.size;
    buffer[size++] = (char)scanner->just_returned_variable_name;
    buffer[size++] = (char)scanner->just_returned_bare_dollar;
    buffer[size++] = (char)scanner->just_exited_string;
    buffer[size++] = (char)scanner->test_pattern_depth;
    buffer[size++] = (char)scanner->after_case_opener;
    buffer[size++] = (char)scanner->saw_pipe_in_case;
    buffer[size++] = (char)(scanner->variable_name_col & 0xff);
    buffer[size++] = (char)(scanner->variable_name_col >> 8);

    if (scanner->context_stack.size) {
        memcpy(buffer + size, scanner->context_stack.contents, scanner->context_stack.size);
        size += scanner->context_stack.size;
    }

    for (uint32_t i = 0; i < scanner->heredocs.size; i++) {
        Heredoc *heredoc = array_get(&scanner->heredocs, i);
        if (size + 3 + sizeof(uint32_t) + heredoc->delimiter.size >=
            TREE_SITTER_SERIALIZATION_BUFFER_SIZE) {
            return 0;
        }

        buffer[size++] = (char)heredoc->is_raw;
        buffer[size++] = (char)heredoc->started;
        buffer[size++] = (char)heredoc->allows_indent;

        memcpy(&buffer[size], &heredoc->delimiter.size, sizeof(uint32_t));
        size += sizeof(uint32_t);
        if (heredoc->delimiter.size > 0) {
            memcpy(&buffer[size], heredoc->delimiter.contents,
                   heredoc->delimiter.size);
            size += heredoc->delimiter.size;
        }
    }
    return size;
}

// code-gauge-allow functionNcss -- Restore both stacks in serialization order, reusing their allocated buffers.
static void deserialize(Scanner *scanner, const char *buffer, unsigned length) {
    if (length == 0) {
        reset(scanner);
    } else {
        uint32_t size = 0;
        scanner->last_glob_paren_depth = buffer[size++];
        scanner->ext_was_in_double_quote = buffer[size++];
        scanner->ext_saw_outside_quote = buffer[size++];
        uint32_t context_stack_size = (unsigned char)buffer[size++];
        uint32_t heredoc_count = (unsigned char)buffer[size++];
        scanner->just_returned_variable_name = buffer[size++];
        scanner->just_returned_bare_dollar = buffer[size++];
        scanner->just_exited_string = buffer[size++];
        scanner->test_pattern_depth = (uint8_t)buffer[size++];
        scanner->after_case_opener = buffer[size++];
        scanner->saw_pipe_in_case = buffer[size++];
        scanner->variable_name_col = (uint8_t)buffer[size++];
        scanner->variable_name_col |= (uint16_t)((uint8_t)buffer[size++] << 8);

        array_reserve(&scanner->context_stack, context_stack_size);
        scanner->context_stack.size = context_stack_size;
        if (context_stack_size) {
            memcpy(scanner->context_stack.contents, buffer + size, context_stack_size);
            size += context_stack_size;
        }

        for (uint32_t i = 0; i < heredoc_count; i++) {
            Heredoc *heredoc = NULL;
            if (i < scanner->heredocs.size) {
                heredoc = array_get(&scanner->heredocs, i);
            } else {
                Heredoc new_heredoc = heredoc_new();
                array_push(&scanner->heredocs, new_heredoc);
                heredoc = array_back(&scanner->heredocs);
            }

            heredoc->is_raw = buffer[size++];
            heredoc->started = buffer[size++];
            heredoc->allows_indent = buffer[size++];

            memcpy(&heredoc->delimiter.size, &buffer[size], sizeof(uint32_t));
            size += sizeof(uint32_t);
            array_reserve(&heredoc->delimiter, heredoc->delimiter.size);

            if (heredoc->delimiter.size > 0) {
                memcpy(heredoc->delimiter.contents, &buffer[size],
                       heredoc->delimiter.size);
                size += heredoc->delimiter.size;
            }
        }
        trim_heredocs(scanner, heredoc_count);
        assert(size == length);
    }
}

/**
 * Consume a "word" in POSIX parlance, and returns it unquoted.
 *
 * This is an approximate implementation that doesn't deal with any
 * POSIX-mandated substitution, and assumes the default value for
 * IFS.
 */
static bool advance_word(TSLexer *lexer, String *unquoted_word) {
    bool empty = true;

    int32_t quote = 0;
    if (lexer->lookahead == '\'' || lexer->lookahead == '"') {
        quote = lexer->lookahead;
        advance(lexer);
    }

    while (lexer->lookahead &&
           !(quote ? lexer->lookahead == quote || lexer->lookahead == '\r' ||
                         lexer->lookahead == '\n'
                   : iswspace(lexer->lookahead))) {
        if (lexer->lookahead == '\\') {
            advance(lexer);
            if (!lexer->lookahead) {
                return false;
            }
        }
        empty = false;
        array_push(unquoted_word, lexer->lookahead);
        advance(lexer);
    }
    array_push(unquoted_word, '\0');

    if (quote && lexer->lookahead == quote) {
        advance(lexer);
    }

    return !empty;
}

static inline bool scan_raw_dollar(TSLexer *lexer) {
    skip_ws(lexer);

    if (lexer->lookahead == '$') {
        advance(lexer);
        lexer->result_symbol = RAW_DOLLAR;
        lexer->mark_end(lexer);
        return iswspace(lexer->lookahead) || lexer->eof(lexer) ||
               lexer->lookahead == '\"';
    }

    return false;
}

static bool scan_heredoc_start(Heredoc *heredoc, TSLexer *lexer) {
    while (iswspace(lexer->lookahead)) {
        skip(lexer);
    }

    lexer->result_symbol = HEREDOC_START;
    heredoc->is_raw = lexer->lookahead == '\'' || lexer->lookahead == '"' ||
                      lexer->lookahead == '\\';

    bool found_delimiter = advance_word(lexer, &heredoc->delimiter);
    if (!found_delimiter) {
        reset_string(&heredoc->delimiter);
        return false;
    }
    return found_delimiter;
}

static bool scan_heredoc_end_identifier(Heredoc *heredoc, TSLexer *lexer) {
    if (!heredoc->delimiter.size) {
        return false;
    }
    // advance_word includes a trailing NUL in the delimiter.
    for (uint32_t i = 0; i + 1 < heredoc->delimiter.size; i++) {
        if (lexer->lookahead != *array_get(&heredoc->delimiter, i)) {
            return false;
        }
        advance(lexer);
    }
    return true;
}

static bool scan_heredoc_line(Heredoc *heredoc, TSLexer *lexer,
                              enum TokenType middle, enum TokenType end,
                              bool started) {
    while (iswspace(lexer->lookahead)) {
        lexer->advance(lexer, !started);
    }
    lexer->result_symbol = end == SIMPLE_HEREDOC_BODY ? end : middle;
    if (end == SIMPLE_HEREDOC_BODY) {
        lexer->mark_end(lexer);
    }
    return scan_heredoc_end_identifier(heredoc, lexer);
}

static bool scan_heredoc_newline(Scanner *scanner, TSLexer *lexer,
                                 enum TokenType middle, enum TokenType end,
                                 bool started) {
    Heredoc *heredoc = array_back(&scanner->heredocs);
    lexer->advance(lexer, !started);
    if (heredoc->allows_indent) {
        while (iswspace(lexer->lookahead)) {
            advance(lexer);
        }
    }
    lexer->result_symbol = heredoc->started ? middle : end;
    lexer->mark_end(lexer);
    if (!scan_heredoc_end_identifier(heredoc, lexer)) {
        return false;
    }
    if (lexer->result_symbol == HEREDOC_END) {
        trim_heredocs(scanner, scanner->heredocs.size - 1);
    }
    return true;
}

// code-gauge-allow functionNcss -- The token end depends on the previous character and whether the body has started.
// code-gauge-allow functionCognitiveComplexity -- The token end depends on the previous character and whether the body has started.
static bool scan_heredoc_content(Scanner *scanner, TSLexer *lexer,
                                 enum TokenType middle_type,
                                 enum TokenType end_type) {
    bool did_advance = false;
    Heredoc *heredoc = array_back(&scanner->heredocs);

    for (;;) {
        switch (lexer->lookahead) {
        case '\0': {
            if (lexer->eof(lexer) && did_advance) {
                reset_heredoc(heredoc);
                lexer->result_symbol = end_type;
                return true;
            }
            return false;
        }

        case '\\': {
            did_advance = true;
            advance(lexer);
            advance(lexer);
            break;
        }

        case '$': {
            if (heredoc->is_raw) {
                did_advance = true;
                advance(lexer);
                break;
            }
            if (did_advance) {
                lexer->mark_end(lexer);
                lexer->result_symbol = middle_type;
                heredoc->started = true;
                advance(lexer);
                if (iswalpha(lexer->lookahead) || lexer->lookahead == '{' ||
                    lexer->lookahead == '(') {
                    return true;
                }
                break;
            }
            if (middle_type == HEREDOC_BODY_BEGINNING &&
                lexer->get_column(lexer) == 0) {
                lexer->mark_end(lexer);
                lexer->result_symbol = middle_type;
                heredoc->started = true;
                return true;
            }
            return false;
        }

        case '\n':
            if (scan_heredoc_newline(scanner, lexer, middle_type, end_type, did_advance)) {
                return true;
            }
            did_advance = true;
            break;

        default:
            if (lexer->get_column(lexer) == 0 &&
                scan_heredoc_line(heredoc, lexer, middle_type, end_type, did_advance)) {
                return true;
            }
            did_advance = true;
            advance(lexer);
            break;
        }
    }
}

// Subscript flags: $a[(i)pat] ${x[(ws:,:)2]} $a[(n:2:i)pat]
// zshparam(1) "Subscript Flags". Called with the '(' already consumed and
// marked, lookahead on the first flag char. Pattern flags (r R i I k K) mean
// the index is a pattern, so they get their own token. On failure the caller
// still has the plain '(' marked, so nothing needs to backtrack.
static inline bool is_subscript_flag_start(int32_t c) {
    return c > 0 && c < 128 && strchr("wpferRiIkKsnbj", c) != NULL;
}

static bool scan_flag_argument(TSLexer *lexer) {
    int32_t close = lexer->lookahead;
    if (!close || close == ')' || iswspace(close)) {
        return false;
    }
    switch (close) {
    case '(': close = ')'; break;
    case '[': close = ']'; break;
    case '{': close = '}'; break;
    case '<': close = '>'; break;
    }
    advance(lexer);
    while (lexer->lookahead != close) {
        if (lexer->eof(lexer) || lexer->lookahead == '\n') {
            return false;
        }
        advance(lexer);
    }
    advance(lexer);
    return true;
}

static bool scan_subscript_flags(TSLexer *lexer, const bool *valid_symbols) {
    bool is_pattern = false;
    if (lexer->lookahead == ')') {
        return false;
    }
    while (lexer->lookahead != ')') {
        int32_t c = lexer->lookahead;
        if (!is_subscript_flag_start(c)) {
            return false;
        }
        advance(lexer);
        if (strchr("rRiIkK", c)) {
            is_pattern = true;
        } else if (strchr("snbj", c) && !scan_flag_argument(lexer)) {
            return false;
        }
    }
    enum TokenType sym = is_pattern ? SUBSCRIPT_PATTERN_FLAGS : SUBSCRIPT_FLAGS;
    if (!valid_symbols[sym]) {
        return false;
    }
    advance(lexer); // ')'
    lexer->mark_end(lexer);
    lexer->result_symbol = sym;
    return true;
}

static bool scan_posix_class(TSLexer *lexer, int32_t kind) {
    advance(lexer);
    while (lexer->lookahead && lexer->lookahead != '\n') {
        bool closing = lexer->lookahead == kind;
        advance(lexer);
        if (closing && lexer->lookahead == ']') {
            advance(lexer);
            return true;
        }
    }
    return false;
}

static bool scan_pattern_escape(TSLexer *lexer) {
    advance(lexer);
    if (lexer->eof(lexer) || lexer->lookahead == '\n') {
        return false;
    }
    advance(lexer);
    return true;
}

// Quoted text inside a pattern group or bracket class, with the lexer on
// the opening quote. A backslash escapes the next character in "..." and,
// when ansi_c is set, in $'...'. Returns false if the quote isn't closed on
// the line.
static bool scan_quoted_pattern_text(TSLexer *lexer, bool ansi_c) {
    int32_t quote = lexer->lookahead;
    advance(lexer);
    while (lexer->lookahead != quote) {
        if (lexer->eof(lexer) || lexer->lookahead == '\n') return false;
        if ((quote == '"' || ansi_c) && lexer->lookahead == '\\') {
            advance(lexer);
        }
        advance(lexer);
    }
    advance(lexer);
    return true;
}

// Read a bracket class [abc] [^)] []x] [!]x] [[:space:]] [^[:blank:]\#]
// with the lexer on the opening '['. POSIX classes [:name:], [=c=] and
// [.c.] inside it don't close it. Returns false (lexer advanced) if it
// doesn't close on this line; callers then end their token at the last
// mark_end, before the '['.
// code-gauge-allow functionCognitiveComplexity -- Escapes and POSIX character classes affect which bracket closes the outer class.
static bool scan_bracket_class(TSLexer *lexer) {
    advance(lexer); // '['
    if (lexer->lookahead == '^' || lexer->lookahead == '!') {
        advance(lexer);
    }
    if (lexer->lookahead == ']') {
        advance(lexer); // leading ']' is literal
    }
    for (;;) {
        int32_t c = lexer->lookahead;
        if (lexer->eof(lexer) || c == '\n' || c == 0) {
            return false;
        }
        if (c == ']') {
            advance(lexer);
            return true;
        }
        if (c == '\\') {
            if (!scan_pattern_escape(lexer)) return false;
            continue;
        }
        if (c == '[') {
            advance(lexer);
            int32_t kind = lexer->lookahead;
            if ((kind == ':' || kind == '=' || kind == '.') &&
                !scan_posix_class(lexer, kind)) {
                return false;
            }
            continue; // a lone '[' inside a class is literal
        }
        advance(lexer);
    }
}

// Case item starting with '(': zsh's optional opening paren, or a group at
// the start of the pattern? (free|net)bsd*) and (a|b):*) are groups,
// (a) and (a|b) y are openers. Read to the matching ')' and look at the
// next character: blank / ; / newline / EOF means opener; anything else
// (pattern text, ')' or '|') means the '(' begins a group and the whole
// value is one extglob_pattern. With the lexer on '('. Returns true with
// result_symbol set, or false if it isn't a group (caller emits the
// opener: the '(' is already marked).
static bool scan_case_character(TSLexer *lexer, uint32_t *depth) {
    switch (lexer->lookahead) {
    case '\\': return scan_pattern_escape(lexer);
    case '[': return scan_bracket_class(lexer);
    case '(': (*depth)++; break;
    case ')': (*depth)--; break;
    }
    advance(lexer);
    return true;
}

static bool scan_case_pattern_rest(TSLexer *lexer, uint32_t depth);

static bool scan_case_group_pattern(TSLexer *lexer, bool always_group) {
    advance(lexer); // '('
    lexer->mark_end(lexer);
    uint32_t depth = 1;
    while (depth > 0) {
        int32_t c = lexer->lookahead;
        if (lexer->eof(lexer) || c == 0 || c == '\n') {
            return false;
        }
        if (!scan_case_character(lexer, &depth)) {
            return false;
        }
    }
    int32_t n = lexer->lookahead;
    if (!always_group &&
        (lexer->eof(lexer) || n == 0 || iswspace(n) || n == ';')) {
        return false; // "(pattern)" then blank: the opener form
    }
    return scan_case_pattern_rest(lexer, depth);
}

// Rest of a case pattern from the lexer's position, at group depth `depth`:
// up to the item's ')' or a '|' separating alternatives (both at depth 0),
// a blank, or $ " ' `. Bracket classes are read whole (quotes and $ inside
// them are literal: [" "$TAB]). Emits EXTGLOB_PATTERN.
static bool scan_case_pattern_rest(TSLexer *lexer, uint32_t depth) {
    for (;;) {
        lexer->mark_end(lexer);
        int32_t c = lexer->lookahead;
        if (lexer->eof(lexer) || c == 0 || iswspace(c) || c == ';' ||
            c == '$' || c == '"' || c == '\'' || c == '`') {
            break;
        }
        if (depth == 0 && (c == ')' || c == '|')) {
            break;
        }
        if (!scan_case_character(lexer, &depth)) {
            break;
        }
    }
    lexer->result_symbol = EXTGLOB_PATTERN;
    return true;
}

// One piece of a pattern subscript index, after pattern flags:
// $words[(i)--] ${a[(r)*@*]} ${tmp[(i)\[Zend Modules\]]}. Stops before
// $ " ' ` (those are their own nodes), a newline, or the closing ']'.
// A '[' starts a bracket class only if it closes on the same line;
// otherwise the piece ends before it (mark_end, so no backtracking).
// Plain text is a word, anything with glob characters a glob_pattern.
static inline bool is_subscript_word_char(int32_t c) {
    return iswalnum(c) || (c && strchr("_.,:+=@%/-", (int)c) != NULL);
}

static inline bool is_subscript_key_char(int32_t c) {
    return is_subscript_word_char(c) || (c && strchr(" \t*#", (int)c) != NULL);
}

// code-gauge-allow functionCognitiveComplexity -- one pass over a character class; splitting it hides the state machine
// Whether the text up to ']' is a key of an associative array that the rules
// for an arithmetic index can't read: it holds a blank between two words, a
// '#' after a name (16#ff is a number), or a leading '@' or '*' that isn't the
// whole subscript.
static bool scan_subscript_key(TSLexer *lexer) {
    int32_t first = lexer->lookahead;
    if (iswspace(first)) {
        return false; // [ a b ]: a test command
    }
    enum { OPERATOR, NUMBER, NAME } last = OPERATOR;
    bool is_key = false;
    bool after_blank = false;
    uint32_t length = 0;
    for (; is_subscript_key_char(lexer->lookahead); advance(lexer), length++) {
        int32_t c = lexer->lookahead;
        if (c == ' ' || c == '\t') {
            after_blank = true;
            continue;
        }
        bool is_word = iswalnum(c) || c == '_';
        if (after_blank) {
            is_key |= is_word && last != OPERATOR;
            last = OPERATOR;
        }
        is_key |= c == '#' && last == NAME;
        if (!is_word) {
            last = OPERATOR;
        } else if (last == OPERATOR) {
            last = iswdigit(c) ? NUMBER : NAME;
        }
        after_blank = false;
    }
    return lexer->lookahead == ']' &&
           (is_key || (length > 1 && (first == '@' || first == '*')));
}

static bool scan_pattern_character(TSLexer *lexer, bool *glob) {
    int32_t c = lexer->lookahead;
    if (c == '\\') {
        return scan_pattern_escape(lexer);
    }
    if (c == '[') {
        if (!scan_bracket_class(lexer)) return false;
        *glob = true;
        return true;
    }
    *glob |= !is_subscript_word_char(c);
    advance(lexer);
    return true;
}

static bool scan_subscript_pattern(TSLexer *lexer, const bool *valid_symbols,
                                   bool *moved) {
    bool any = false;
    *moved = false;
    bool glob = false;
    for (;;) {
        int32_t c = lexer->lookahead;
        if (lexer->eof(lexer) || c == 0 || c == '\n' || c == ']' || c == '$' ||
            c == '"' || c == '\'' || c == '`') {
            break;
        }
        *moved = true;
        if (!scan_pattern_character(lexer, &glob)) {
            break;
        }
        any = true;
        lexer->mark_end(lexer);
    }
    if (!any) {
        return false;
    }
    enum TokenType sym = glob ? SUBSCRIPT_PATTERN_GLOB : SUBSCRIPT_PATTERN_WORD;
    if (!valid_symbols[sym]) {
        // Only one kind is ever valid alone in practice; prefer what fits.
        sym = valid_symbols[SUBSCRIPT_PATTERN_GLOB] ? SUBSCRIPT_PATTERN_GLOB
                                                    : SUBSCRIPT_PATTERN_WORD;
        if (!valid_symbols[sym]) {
            return false;
        }
    }
    lexer->result_symbol = sym;
    return true;
}

// Text in a ${x:-...} / ${x:+...} / ${x:=...} / ${x:?...} value that
// starts with a character which outside ${} would be shell syntax:
// ( ) < > | ; &. In the value they're literal, as in ${X:-(none)} and
// "${X:-<unset>}". Reads up to $ " ' ` whitespace or an unmatched '}'.
// Only starts on one of those characters, so ordinary words keep their
// usual tokens.
static inline bool is_default_word_start(int32_t c) {
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '|' ||
           c == ';' || c == '&';
}

// code-gauge-allow functionCognitiveComplexity -- Escaped braces and balanced braces both affect where a default value ends.
static bool scan_default_word(TSLexer *lexer) {
    if (!is_default_word_start(lexer->lookahead)) {
        return false;
    }
    uint32_t depth = 0;
    for (;;) {
        int32_t c = lexer->lookahead;
        if (lexer->eof(lexer) || c == 0 || c == '$' || c == '"' || c == '\'' ||
            c == '`' || iswspace(c)) {
            break;
        }
        if (c == '{') {
            depth++;
        } else if (c == '}') {
            if (depth == 0) {
                break;
            }
            depth--;
        }
        if (c == '\\') {
            if (!scan_pattern_escape(lexer)) break;
        } else {
            advance(lexer);
        }
        lexer->mark_end(lexer);
    }
    lexer->result_symbol = DEFAULT_WORD;
    return true;
}

static bool continues_test_pattern(TSLexer *lexer) {
    int32_t n = lexer->lookahead;
    return n != 0 && !iswspace(n) && n != ']' && n != ')' && n != '&' &&
           n != '|' && n != ';';
}

static bool scan_test_character(TSLexer *lexer, uint32_t *depth, bool *glob) {
    int32_t c = lexer->lookahead;
    if (c == '$') {
        advance(lexer);
        int32_t n = lexer->lookahead;
        // A dollar without an expansion is literal, as in (#b)[^$]#($)*.
        if (iswalnum(n) || (n > 0 && n < 128 && strchr("_{('\"#*@?$!-+~^=", n))) {
            return false;
        }
        *glob = true;
        return true;
    }
    if (c == '|' && !*depth) {
        advance(lexer);
        if (lexer->lookahead == '|') return false;
        *glob = true;
        return true;
    }
    if (c == '(') {
        advance(lexer);
        if (lexer->lookahead == '#') {
            return false;
        }
        (*depth)++;
        *glob = true;
        return true;
    }
    if (c == ')') {
        (*depth)--;
    }
    return scan_pattern_character(lexer, glob);
}

static bool separates_test_pattern(int32_t c, uint32_t depth) {
    if (c == ' ' || c == '\t') return depth == 0;
    return iswspace(c);
}

// code-gauge-allow functionNcss -- A pattern may continue across an expansion, so group depth and the last complete token move together.
// code-gauge-allow functionCognitiveComplexity -- A pattern may continue across an expansion, so group depth and the last complete token move together.
static bool scan_test_pattern(Scanner *scanner, TSLexer *lexer,
                              const bool *valid_symbols, bool *moved,
                              uint32_t opened, bool allow_close_start) {
    // opened == 1: the caller already consumed (and marked) a '('.
    // Groups opened in earlier pieces are carried in test_pattern_depth,
    // so @(*${x}.tar.xz|*.asc) closes in a later piece.
    uint32_t depth = scanner->test_pattern_depth + opened;
    bool any = opened > 0;
    bool glob = opened > 0;
    *moved = opened > 0;
    for (;;) {
        int32_t c = lexer->lookahead;
        if (lexer->eof(lexer) || c == 0 || separates_test_pattern(c, depth) || c == ']' ||
            c == '"' || c == '\'' || c == '`' || c == ';') {
            break;
        }
        if (c == '&') {
            break;
        }
        if (c == ')' && !depth) {
            // A close after an expansion may end a glob group or a [[ ... ]]
            // condition. Only a following pattern character selects the glob.
            if (any || !allow_close_start) {
                break;
            }
            *moved = true;
            advance(lexer);
            if (!continues_test_pattern(lexer)) {
                break;
            }
            glob = true;
        } else {
            *moved = true;
            if (!scan_test_character(lexer, &depth, &glob)) {
                break;
            }
        }
        any = true;
        lexer->mark_end(lexer);
    }
    if (!any) {
        return false;
    }
    enum TokenType sym = glob ? TEST_PATTERN_GLOB : TEST_PATTERN_WORD;
    if (!valid_symbols[sym]) {
        return false;
    }
    scanner->test_pattern_depth =
        depth > UINT8_MAX ? UINT8_MAX : (uint8_t)depth;
    lexer->result_symbol = sym;
    return true;
}

static bool scan_quote(Scanner *scanner, TSLexer *lexer,
                       const bool *valid_symbols, enum TokenType symbol,
                       bool closing) {
    if (!valid_symbols[symbol]) {
        return false;
    }
    if (!closing) {
        skip_ws_maybe_nl(lexer, valid_symbols);
    }
    int32_t quote = symbol == DOUBLE_QUOTE ? '"' : '\'';
    if (lexer->lookahead != quote) {
        return false;
    }
    context_type_t ctx = symbol == DOUBLE_QUOTE ? CTX_STRING : CTX_RAW_STRING;
    if (closing) {
        if (get_current_context(scanner) == ctx) {
            exit_context(scanner);
        }
        scanner->just_exited_string = true;
    } else {
        enter_context(scanner, ctx);
    }
    advance(lexer);
    lexer->mark_end(lexer);
    lexer->result_symbol = symbol;
    return true;
}

enum EscapeResult { NO_ESCAPE, ESCAPED_PAREN, OTHER_ESCAPE };

static enum EscapeResult scan_escaped_parenthesis(TSLexer *lexer,
                                                  const bool *valid_symbols) {
    if ((lexer->lookahead == '(' && valid_symbols[ESCAPED_OPEN_PAREN]) ||
        (lexer->lookahead == ')' && valid_symbols[ESCAPED_CLOSE_PAREN])) {
        lexer->result_symbol = lexer->lookahead == '(' ? ESCAPED_OPEN_PAREN : ESCAPED_CLOSE_PAREN;
        advance(lexer);
        lexer->mark_end(lexer);
        return ESCAPED_PAREN;
    }
    return OTHER_ESCAPE;
}

static enum EscapeResult scan_continuations(TSLexer *lexer,
                                            const bool *valid_symbols,
                                            bool inside_test) {
    while (lexer->lookahead == '\\') {
        skip(lexer);
        if (lexer->lookahead == '\r') {
            skip(lexer);
        }
        if (lexer->lookahead == '\n') {
            skip(lexer);
            if (inside_test) {
                skip_wsnl(lexer);
            } else {
                skip_ws_maybe_nl(lexer, valid_symbols);
            }
            continue;
        }
        return scan_escaped_parenthesis(lexer, valid_symbols);
    }
    return NO_ESCAPE;
}

static bool scan(Scanner *scanner, TSLexer *lexer, const bool *valid_symbols) {

    // Was the scanner entered on a blank (before any handler skipped it)?
    bool scan_started_on_blank = iswspace(lexer->lookahead);
    // Set when a handler skipped blanks and fell through without a token.
    bool skipped_blank_before = false;

    // (See note_variable_name. Not set for assignment names: id=x:$h.)
    bool was_just_variable_name =
        scanner->just_returned_variable_name &&
        lexer->get_column(lexer) == scanner->variable_name_col;
    scanner->just_returned_variable_name = false;
    scanner->variable_name_col = 0;

    bool was_just_bare_dollar = scanner->just_returned_bare_dollar;
    scanner->just_returned_bare_dollar = false;

    bool was_just_exited_string = scanner->just_exited_string;
    scanner->just_exited_string = false;

    // Only meaningful for the token right after a case item's '('
    bool was_after_case_opener = scanner->after_case_opener;
    scanner->after_case_opener = false;

    // Empty assignment value (`var=` followed by whitespace, newline or a
    // terminator). Must run before handlers that skip whitespace and
    // newlines (e.g. BARE_DOLLAR hunting for a `$`), which would consume the
    // newline after `=` and take a word on the next line as the value. In
    // zsh any whitespace after `=` means the value is empty.
    // Not inside ${...}: there "${x:+ (y)}" may have a blank before the
    // value, which DEFAULT_WORD handles; the later EMPTY_VALUE check covers
    // genuinely empty defaults.
    if (valid_symbols[EMPTY_VALUE] && !in_error_recovery(valid_symbols) &&
        !in_parameter_expansion(scanner) &&
        (iswspace(lexer->lookahead) || lexer->eof(lexer) ||
         lexer->lookahead == ';' || lexer->lookahead == '&' ||
         lexer->lookahead == '}')) {
        lexer->mark_end(lexer);
        lexer->result_symbol = EMPTY_VALUE;
        return true;
    }

    if (valid_symbols[SUBSCRIPT_KEY] && !in_error_recovery(valid_symbols) &&
        get_current_context(scanner) == CTX_SUBSCRIPT_KEY) {
        while (lexer->lookahead != ']' && !lexer->eof(lexer)) {
            advance(lexer);
        }
        lexer->mark_end(lexer);
        lexer->result_symbol = SUBSCRIPT_KEY;
        exit_context(scanner);
        enter_context(scanner, CTX_SUBSCRIPT);
        return true;
    }

    // The internal lexer would take the `:t` of `1:total` for a modifier,
    // which can follow only an expansion, and there only without a blank.
    if (valid_symbols[TERNARY_COLON] && !in_error_recovery(valid_symbols)) {
        while (iswspace(lexer->lookahead)) {
            skip(lexer);
            skipped_blank_before = true;
        }
        if (lexer->lookahead == ':') {
            bool modifiable =
                valid_symbols[MODIFIER_OTHER] && !skipped_blank_before;
            advance(lexer);
            if (!modifiable || !(is_modifier_letter(lexer->lookahead) ||
                                 lexer->lookahead == 'f' ||
                                 lexer->lookahead == 'F')) {
                lexer->mark_end(lexer);
                lexer->result_symbol = TERNARY_COLON;
                return true;
            }
            return scan_modifier_other(lexer);
        }
    }

    // Identifier inside arithmetic: [A-Za-z_][A-Za-z0-9_]*. Lexed here so
    // the shell word token (which would take `a,` `i++` `a-b` whole) never
    // sees it.
    if (valid_symbols[ARITHMETIC_WORD] && !in_error_recovery(valid_symbols) &&
        (get_current_context(scanner) == CTX_ARITHMETIC ||
         get_current_context(scanner) == CTX_PARAMETER)) {
        while (lexer->lookahead == ' ' || lexer->lookahead == '\t' ||
               lexer->lookahead == '\n' || lexer->lookahead == '\r') {
            skip(lexer);
        }
        if (iswalpha(lexer->lookahead) || lexer->lookahead == '_') {
            while (iswalnum(lexer->lookahead) || lexer->lookahead == '_') {
                advance(lexer);
            }
            lexer->mark_end(lexer);
            lexer->result_symbol = ARITHMETIC_WORD;
            return true;
        }
        // ##a is the character code of a (##\n of a newline), #name the
        // code of the first character of $name. Inside arithmetic '#' isn't
        // a comment, so this has to come before the comment extra.
        if (lexer->lookahead == '#' && valid_symbols[ARITHMETIC_CHAR_CODE] &&
            !valid_symbols[HASH_PATTERN]) {
            advance(lexer);
            if (lexer->lookahead == '#') {
                advance(lexer);
                // ##$chr: the code of $chr's value. Emit just "##"; the
                // expansion follows as the rest of the same operand.
                if (lexer->lookahead == '$') {
                    lexer->mark_end(lexer);
                    lexer->result_symbol = ARITHMETIC_CHAR_CODE;
                    return true;
                }
                if (lexer->lookahead == '\\') {
                    advance(lexer);
                }
                if (!lexer->eof(lexer) && lexer->lookahead != '\n') {
                    advance(lexer);
                    lexer->mark_end(lexer);
                    lexer->result_symbol = ARITHMETIC_CHAR_CODE;
                    return true;
                }
                return false;
            }
            if (iswalpha(lexer->lookahead) || lexer->lookahead == '_') {
                while (iswalnum(lexer->lookahead) || lexer->lookahead == '_') {
                    advance(lexer);
                }
                lexer->mark_end(lexer);
                lexer->result_symbol = ARITHMETIC_CHAR_CODE;
                return true;
            }
            // A lone '#' is $#, the argument count: (( # > 0 ))
            if (valid_symbols[ARITHMETIC_WORD]) {
                lexer->mark_end(lexer);
                lexer->result_symbol = ARITHMETIC_WORD;
                return true;
            }
            return false; // lexer moved: only skips the handlers below here
        }
    }

    // Only at the start of the operand: both piece kinds are valid there.
    // Operands starting with $ " ' ` fall through to the normal handlers.
    if (valid_symbols[TEST_PATTERN_WORD] && valid_symbols[TEST_PATTERN_GLOB] &&
        !in_error_recovery(valid_symbols)) {
        bool adjacent = scanner->test_pattern_depth ||
                        (lexer->lookahead != ' ' && lexer->lookahead != '\t');
        if (!adjacent) {
            while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                skip(lexer);
            }
            // Handlers below must still know there was a blank here:
            // CONCAT in particular may not join across it ([[ $x = $y ]]).
            skipped_blank_before = true;
        }
        int32_t c = lexer->lookahead;
        // Mid-pattern (adjacent to the previous piece) a piece may start
        // with ')' or '|': ((#s)|*:)${x}. A following '|' makes it '||',
        // which scan_test_pattern hands back to the internal lexer.
        if (c != '$' && c != '"' && c != '\'' && c != '`' && c != ']' &&
            ((c != ')' && c != '|') || adjacent) && c != '&' &&
            !separates_test_pattern(c, scanner->test_pattern_depth) && c != 0) {
            bool moved = false;
            uint32_t depth = 0;
            if (c == '(') {
                advance(lexer);
                lexer->mark_end(lexer);
                if (lexer->lookahead == '#') {
                    advance(lexer);
                    if (lexer->lookahead == 'q') {
                        // (#qN) qualifier: the grammar's '(' '#q' tokens
                        // handle it; the internal lexer restarts at '('.
                        return false;
                    }
                    // (#i) (#b) (#a2) (#s) ... extended glob flags
                    bool any_flag = false;
                    while (iswalnum(lexer->lookahead) ||
                           lexer->lookahead == '.' || lexer->lookahead == ',') {
                        advance(lexer);
                        any_flag = true;
                    }
                    if (any_flag && lexer->lookahead == ')' &&
                        valid_symbols[ZSH_EXTENDED_GLOB_FLAGS]) {
                        advance(lexer);
                        lexer->mark_end(lexer);
                        lexer->result_symbol = ZSH_EXTENDED_GLOB_FLAGS;
                        return true;
                    }
                    return false;
                }
                depth = 1;
            }
            if (scan_test_pattern(scanner, lexer, valid_symbols, &moved, depth,
                                  adjacent)) {
                return true;
            }
            if (moved) {
                return false;
            }
        }
    }

    if (valid_symbols[DEFAULT_WORD] && !in_error_recovery(valid_symbols) &&
        in_parameter_expansion(scanner)) {
        // "${x:+ (${y}ms)}": blanks may precede a word.
        while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
            skip(lexer);
            skipped_blank_before = true;
        }
        if (is_default_word_start(lexer->lookahead)) {
            return scan_default_word(lexer);
        }
        // Inside "..." zsh doesn't pair braces in a value, so a '{' there
        // is one literal character: "${${Q:+{}:-x}" has the value '{' and
        // the '}' closes. (Unquoted they pair, ${Q:+{}x} is '{}x', which
        // the word token's {...} pieces cover.)
        if (lexer->lookahead == '{') {
            for (uint32_t i = scanner->context_stack.size; i > 0; i--) {
                if (*array_get(&scanner->context_stack, i - 1) == CTX_STRING) {
                    advance(lexer);
                    lexer->mark_end(lexer);
                    lexer->result_symbol = DEFAULT_WORD;
                    return true;
                }
            }
        }
    }

    if ((valid_symbols[SUBSCRIPT_PATTERN_WORD] ||
         valid_symbols[SUBSCRIPT_PATTERN_GLOB]) &&
        !in_error_recovery(valid_symbols)) {
        bool moved = false;
        if (scan_subscript_pattern(lexer, valid_symbols, &moved)) {
            return true;
        }
        if (moved) {
            return false; // lexer advanced; can't hand off to other handlers
        }
    }

    // Inside arithmetic only a piece can follow a piece directly ($x$y,
    // x$i, $(cmd)$x); an operator (a++ a-b x+=1) or bracket never joins.
    // (Subscripts run in CTX_SUBSCRIPT, so a[foo::bar] isn't affected.)
    bool arith_no_concat =
        get_current_context(scanner) == CTX_ARITHMETIC &&
        !(lexer->lookahead == '$' || lexer->lookahead == '`' ||
          lexer->lookahead == '"' || lexer->lookahead == '\'' ||
          iswalnum(lexer->lookahead) || lexer->lookahead == '_');
    if ((valid_symbols[CONCAT] || valid_symbols[CONCAT_REGEX]) &&
        !in_error_recovery(valid_symbols) && !skipped_blank_before &&
        !arith_no_concat) {
        context_type_t ctx = get_current_context(scanner);

        // ${x##$y *}: a blank is part of a pattern, not the end of a word. After
        // an error the context can be stale; only a pattern can end with '}'.
        if ((lexer->lookahead == ' ' || lexer->lookahead == '\t') &&
            in_pattern_context(scanner) && valid_symbols[CLOSING_BRACE] &&
            !valid_symbols[NEWLINE]) {
            while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                skip(lexer);
            }
            lexer->mark_end(lexer);
            skipped_blank_before = true;
            scan_started_on_blank = true;
            if (valid_symbols[CONCAT] && lexer->lookahead != '}' &&
                lexer->lookahead != '/' && !lexer->eof(lexer)) {
                lexer->result_symbol = CONCAT;
                return true;
            }
            goto after_concat;
        }

        // After $x a ':' is a modifier only if a modifier letter follows
        // (modifiers are lexed with their ':', :h :t2 :s/ ...); otherwise
        // it's a literal ':' joined to the word: $0::$cmd, $a:$b.
        if (lexer->lookahead == ':' && was_just_variable_name &&
            valid_symbols[CONCAT]) {
            lexer->mark_end(lexer); // zero-width; the advance only peeks
            advance(lexer);
            int32_t m = lexer->lookahead;
            if (valid_symbols[MODIFIER_OTHER] && scan_modifier_other(lexer)) {
                return true;
            }
            if (is_modifier_letter(m)) {
                return false; // a modifier: the internal lexer takes it
            }
            lexer->result_symbol = CONCAT;
            return true;
        }

        if (!(lexer->lookahead == 0 || iswspace(lexer->lookahead) ||
              lexer->lookahead == '>' || lexer->lookahead == '<' ||
              (lexer->lookahead == ')' &&
               (valid_symbols[CLOSING_PAREN] ||
                valid_symbols[CLOSING_DOUBLE_PAREN])) ||
              (lexer->lookahead == '(' && !valid_symbols[CONCAT_REGEX]) ||
              lexer->lookahead == ';' || lexer->lookahead == '&' ||
              lexer->lookahead == '|' || lexer->lookahead == '{' ||
              // prevent concat over newline after string ends
              (was_just_exited_string && lexer->lookahead == '\n') ||
              (lexer->lookahead == '"' && ctx == CTX_STRING) ||
              // (No "just after a NEWLINE" check: CONCAT can't be valid at
              // a statement start, and the flag goes stale when the
              // internal lexer produces the next tokens, as in
              // `# c<newline>h t:$x`, where it blocked the concat.)
              // Prevent recursion on / pattern
              (lexer->lookahead == '/' &&
               (ctx == CTX_PARAMETER_PATTERN_SUBSTITUTE ||
                ctx == CTX_MODIFIER_SUBST)) ||
              (lexer->lookahead == '}' &&
               (in_parameter_expansion(scanner) ||
                get_current_context(scanner) == CTX_COMPOUND)) ||
              // Split subscript out
              (lexer->lookahead == ']' && valid_symbols[CLOSING_BRACKET]) ||
              // In a pattern ${x//$'\e'[0-9]#m/} a '[' after a string
              // is a bracket class, not a subscript ($y[1] is still caught
              // by was_just_variable_name).
              (lexer->lookahead == '[' &&
               ((in_parameter_expansion(scanner) &&
                 !in_pattern_context(scanner)) ||
                was_just_variable_name)) || // Suppress CONCAT after $var when [
              (lexer->lookahead == ':' &&
               was_just_variable_name) || // Suppress CONCAT after $var when :
              (lexer->lookahead == '`' && ctx == CTX_BACKTICK))) {
            // follows

            TSSymbol concat_type =
                valid_symbols[CONCAT_REGEX] ? CONCAT_REGEX : CONCAT;
            // So for a`b`, we want to return a concat. We check if the
            // 2nd backtick has whitespace after it, and if it does we
            // return concat.
            if (lexer->lookahead == '`' && ctx != CTX_BACKTICK) {
                lexer->mark_end(lexer);
                advance(lexer);
                bool was_escape = false;
                while ((lexer->lookahead != '`' || was_escape) &&
                       !lexer->eof(lexer)) {
                    advance(lexer);
                    was_escape = false;
                    if (lexer->lookahead == '\\') {
                        was_escape = true;
                    }
                }
                if (lexer->eof(lexer)) {
                    return false;
                }
                // A backtick right after a word piece always continues the
                // word ($p`ls`, "a"`b`c). The end was marked before the
                // backtick, so the concat stays zero-width. (Falling through
                // to the generic path below re-marked the end after the
                // whole `...`, so the concat swallowed it, and with it the
                // newline after: `p="$p"`ls`` then `done` on the next line
                // became one command.)
                lexer->result_symbol = concat_type;
                return true;
            }
            // strings w/ expansions that contains escaped quotes or
            // backslashes need this to return a concat
            if (lexer->lookahead == '\\') {
                lexer->mark_end(lexer);
                advance(lexer);
                // Any escaped character but a blank or a paren continues the
                // word: zstyle :completion:\*:x, "${b}\`x\`" (an escaped
                // backtick, not a command substitution).
                if (!lexer->eof(lexer) && !iswspace(lexer->lookahead) &&
                    lexer->lookahead != '(' && lexer->lookahead != ')') {
                    lexer->result_symbol = concat_type;
                    return true;
                }
                // \( and \) are escaped parens (e.g. find ... \( ... \)).
                // Return false here so tree-sitter rewinds to the mark_end
                // position (before \), letting the internal grammar lexer
                // match \( as a word token via seq('\\', noneOf('\\s')).
                if (lexer->lookahead == '(' || lexer->lookahead == ')') {
                    return false;
                }
                if (lexer->eof(lexer)) {
                    return false;
                }
                // A line continuation right after a word: zsh drops the
                // \<newline>, so if the next line starts with more of a
                // word ('a'\<newline>'b' is the word 'a''b') this is a
                // concatenation. Otherwise (blank, operator,
                // closer) it only separates: decline, so the continuation
                // is skipped as whitespace instead of falling through to
                // the NEWLINE handler, which would end the command.
                // Declining can't be done by returning false: the internal
                // lexer would skip the continuation but can't produce the
                // scanner-only tokens ('$' ...) that may follow. Instead
                // step over it here and carry on as after any blank.
                if (lexer->lookahead == '\r') {
                    advance(lexer);
                }
                if (lexer->lookahead == '\n') {
                    int32_t c;
                    advance(lexer);
                    c = lexer->lookahead;
                    if (!lexer->eof(lexer) && !iswspace(c) && c != ';' &&
                        c != '&' && c != '|' && c != '<' && c != '>' &&
                        c != '(' && c != ')' && c != '}' && c != ']' &&
                        c != '\\') {
                        // The concat covers the continuation, so the next
                        // scan starts at the word's next piece (a '$' there
                        // is a scanner-only token the internal lexer can't
                        // produce after skipping the continuation itself).
                        lexer->mark_end(lexer);
                        lexer->result_symbol = concat_type;
                        return true;
                    }
                    // Skipping the blanks moves the token start past the
                    // '\', the newline and themselves.
                    while (lexer->lookahead == ' ' ||
                           lexer->lookahead == '\t') {
                        skip(lexer);
                    }
                    lexer->mark_end(lexer);
                    skipped_blank_before = true;
                    scan_started_on_blank = true;
                    goto after_concat;
                }
                // In a pattern an escape after a string continues the
                // pattern: ${out//$'\e'\[[0-9;]#m/}. (Elsewhere this path
                // still falls through as before.)
                if (in_pattern_context(scanner)) {
                    lexer->result_symbol = concat_type;
                    return true;
                }
            } else {
                lexer->mark_end(lexer);
                lexer->result_symbol = concat_type;
                return true;
            }
        } else {
        }
    }
after_concat:

    // End of a modifier chain ($x:h:t, $f:s/a/b/; zero-width, always
    // emitted, so it can also pop CTX_MODIFIER_SUBST). Not before another
    // modifier (':' + a modifier letter, or ':G' after s///) or a
    // substitution's '/'. Where a replacement may start or continue
    // (REGEX_NO_SLASH valid) only a blank or a word-ending character ends
    // it; anywhere else (after :h) any other character does: $x:hfoo.
    if (valid_symbols[SUBST_END] && !in_error_recovery(valid_symbols)) {
        int32_t c = lexer->lookahead;
        bool end;
        lexer->mark_end(lexer);
        if (c == ':') {
            advance(lexer); // peek: the token stays zero-width
            int32_t m = lexer->lookahead;
            if (valid_symbols[MODIFIER_OTHER] && scan_modifier_other(lexer)) {
                return true;
            }
            end = !(is_modifier_letter(m) || m == 'G');
            if (end && valid_symbols[REGEX_NO_SLASH]) {
                end = false; // a ':' starting the replacement: s/x/:/
            }
        } else if (c == '/') {
            // $file:h/x: only a substitution has a '/' of its own
            context_type_t ctx = get_current_context(scanner);
            end = ctx != CTX_MODIFIER_SUBST && ctx != CTX_PARAMETER_PATTERN_SUBSTITUTE;
        } else if (valid_symbols[REGEX_NO_SLASH]) {
            end = lexer->eof(lexer) || iswspace(c) || c == '}' || c == ')' ||
                  c == '"' || c == '`' || c == ';' || c == '|' || c == '&' ||
                  c == ']';
        } else {
            end = true;
        }
        if (end) {
            if (get_current_context(scanner) == CTX_MODIFIER_SUBST) {
                exit_context(scanner);
            }
            lexer->result_symbol = SUBST_END;
            return true;
        }
        if (c == ':') {
            return false; // the lexer moved: let it lex the ':'
        }
    }

    // Quotes. Whether a quote closes is read from the valid symbols, not the
    // context stack: inside "..." a single quote is literal (SINGLE_QUOTE is
    // never valid there), inside '...' DOUBLE_QUOTE is never valid, while at
    // an opening position both are, except directly after '$' ($'...',
    // $"..."). An opening quote the scanner never saw (after a \-newline,
    // lexed by the internal lexer) then simply has no context to pop, which
    // keeps the stack balanced instead of inverting every later string.
    if (scan_quote(scanner, lexer, valid_symbols, DOUBLE_QUOTE, !valid_symbols[SINGLE_QUOTE]) ||
        scan_quote(scanner, lexer, valid_symbols, SINGLE_QUOTE,
                   !valid_symbols[DOUBLE_QUOTE] && !was_just_bare_dollar)) {
        return true;
    }

    if (valid_symbols[BACKTICK]) {
        if (get_current_context(scanner) != CTX_BACKTICK) {
            skip_ws_maybe_nl(lexer, valid_symbols);

            if (lexer->lookahead == '`') {
                // Entering a string context
                enter_context(scanner, CTX_BACKTICK);
                advance(lexer);
                lexer->mark_end(lexer);
                lexer->result_symbol = BACKTICK;
                return true;
            }
        } else if (lexer->lookahead == '`') {
            // Exiting a string context
            exit_context(scanner);

            advance(lexer);
            lexer->mark_end(lexer);
            lexer->result_symbol = BACKTICK;
            return true;
        }
    }

    // Resolve and absorb newlines when requested
    if (valid_symbols[NEWLINE] && !in_error_recovery(valid_symbols)) {
        skip_ws(lexer);
        if (lexer->lookahead == '\n') {
            while (iswspace(lexer->lookahead)) {
                skip(lexer);
            }
            lexer->mark_end(lexer);
            lexer->result_symbol = NEWLINE;
            if (valid_symbols[IN_AFTER_NEWLINE] && lexer->lookahead == 'i') {
                advance(lexer);
                if (lexer->lookahead == 'n') {
                    advance(lexer);
                    if (iswspace(lexer->lookahead) || lexer->eof(lexer) ||
                        lexer->lookahead == ';') {
                        lexer->mark_end(lexer);
                        lexer->result_symbol = IN_AFTER_NEWLINE;
                    }
                }
            }
            return true;
        } else if (lexer->lookahead == '\\') {
            lexer->mark_end(lexer);
            advance(lexer);
            if (lexer->lookahead == '(' || lexer->lookahead == ')') {
                // \( and \) are escaped parens used as word characters
                // (e.g. find ... \( ... \)). Emit as distinct tokens so
                // the grammar can treat them as word tokens.
                bool is_open = lexer->lookahead == '(';
                advance(lexer);
                lexer->mark_end(lexer);
                lexer->result_symbol =
                    is_open ? ESCAPED_OPEN_PAREN : ESCAPED_CLOSE_PAREN;
                return true;
            } else if (lexer->lookahead == '\n') {
                // Line continuation: skip the backslash and newline
                skip(lexer);
                skip_ws(lexer);
            } else {
                // we consumed things we should not have
                lexer->mark_end(lexer);
            }
        }
    }

    // Dedicated context-aware brace handler - handles closing braces for
    // different contexts
    // ${arr[@]:# } has a whitespace pattern. Patterns may also be empty
    // (${x:#}), so '}' is valid here too; don't let this handler skip the
    // blank and close the expansion before the pattern handler sees it.
    bool pattern_may_start =
        (valid_symbols[PATTERN_SUFFIX_START] || valid_symbols[PATTERN_START]) &&
        get_current_context(scanner) == CTX_PARAMETER &&
        (lexer->lookahead == ' ' || lexer->lookahead == '\t');
    if (valid_symbols[CLOSING_BRACE] && !in_error_recovery(valid_symbols) &&
        !pattern_may_start) {
        context_type_t active = get_current_context(scanner);

        skip_wsnl(lexer);
        if (lexer->lookahead == '}') {
            if (active == CTX_PARAMETER ||
                active == CTX_PARAMETER_PATTERN_SUFFIX ||
                active == CTX_PARAMETER_PATTERN_SUBSTITUTE) {
                exit_context(scanner);
                lexer->result_symbol = CLOSING_BRACE;
                advance(lexer);
                lexer->mark_end(lexer);
                return true;
            } else if (active == CTX_BRACE_EXPANSION) {
                exit_context(scanner);
                lexer->result_symbol = CLOSING_BRACE;
                advance(lexer);
                lexer->mark_end(lexer);
                return true;
            } else if (active == CTX_COMPOUND) {
                exit_context(scanner);
                lexer->result_symbol = CLOSING_BRACE;
                advance(lexer);
                lexer->mark_end(lexer);
                // A short if going on: `} else` / `} elif` on the same line
                // are one token each (the next '{' opens its own block).
                // On a later line an `else` belongs to an enclosing
                // if ... then ... else.
                if (valid_symbols[BRACE_ELSE] || valid_symbols[BRACE_ELIF]) {
                    while (lexer->lookahead == ' ' ||
                           lexer->lookahead == '\t') {
                        advance(lexer);
                    }
                    if (lexer->lookahead == 'e') {
                        advance(lexer);
                        if (lexer->lookahead == 'l') {
                            advance(lexer);
                            bool is_else = false, is_elif = false;
                            if (lexer->lookahead == 's') {
                                advance(lexer);
                                if (lexer->lookahead == 'e') {
                                    advance(lexer);
                                    is_else = valid_symbols[BRACE_ELSE];
                                }
                            } else if (lexer->lookahead == 'i') {
                                advance(lexer);
                                if (lexer->lookahead == 'f') {
                                    advance(lexer);
                                    is_elif = valid_symbols[BRACE_ELIF];
                                }
                            }
                            int32_t c = lexer->lookahead;
                            bool word_end = lexer->eof(lexer) || iswspace(c) ||
                                            c == '{' || c == '[' || c == '(';
                            if ((is_else || is_elif) && word_end) {
                                lexer->mark_end(lexer);
                                lexer->result_symbol =
                                    is_else ? BRACE_ELSE : BRACE_ELIF;
                            }
                        }
                    }
                }
                return true;
            }

            // Note: CTX_BRACE_EXPANSION closing braces are handled by grammar
            // as token.immediate('}')
        }
    }

    // The second dollar of $$ names the shell process even when followed
    // by a suffix such as .tmp, which would make a lone dollar literal.
    if (was_just_bare_dollar && lexer->lookahead == '$' &&
        valid_symbols[SPECIAL_VARIABLE_NAME] && !in_error_recovery(valid_symbols)) {
        advance(lexer);
        lexer->mark_end(lexer);
        note_variable_name(scanner, lexer);
        lexer->result_symbol = SPECIAL_VARIABLE_NAME;
        return true;
    }

    if ((valid_symbols[BARE_DOLLAR] || valid_symbols[RAW_DOLLAR] ||
         valid_symbols[LITERAL_DOLLAR]) &&
        !in_error_recovery(valid_symbols)) {

        // Only skip whitespace if we're starting with whitespace
        // This preserves whitespace significance for concatenation
        if (iswspace(lexer->lookahead)) {
            if (!valid_symbols[CONCAT]) {
                skip_wsnl(lexer);
            } else if (lexer->lookahead == '\n' || lexer->lookahead == '\r') {
                // Skip newlines even in CONCAT context so that expansions on
                // separate lines inside array literals are recognised.
                // Spaces and tabs are intentionally NOT skipped here because
                // they are meaningful for word concatenation.
                skip_wsnl(lexer);
            }
        }
        if (!valid_symbols[CONCAT] && !valid_symbols[CONCAT_REGEX] &&
            get_current_context(scanner) == CTX_TEST && !valid_symbols[REGEX] &&
            !valid_symbols[REGEX_NO_SLASH] && !valid_symbols[REGEX_NO_SPACE] &&
            !valid_symbols[TEST_PATTERN_WORD] &&
            !valid_symbols[TEST_PATTERN_GLOB]) {
            enum EscapeResult escape = scan_continuations(lexer, valid_symbols, true);
            if (escape != NO_ESCAPE) {
                return escape == ESCAPED_PAREN;
            }
        }

        if (lexer->lookahead == '$') {
            advance(lexer);
            // Special case for ${$} which must be handled with care
            // The / case is for parameter expansion patterns like
            // ${var/pattern/replacement} but should only apply inside parameter
            // expansion context In string context, ?, # and - are special
            // variable names ($?, $#, $-) not bare dollar signs, so RAW_DOLLAR
            // must not be emitted for them there.
            bool in_string = get_current_context(scanner) == CTX_STRING;
            // A '$' that can't start an expansion is a literal character
            // (zsh prints it as is): echo $; "%B$%b" "a$ b" $/ $%. Before
            // the RAW_DOLLAR check, which would take a '$' before a blank
            // in a string, where it's only valid before the closing quote.
            // ('$"' is still RAW_DOLLAR / $"...".)
            int32_t n = lexer->lookahead;
            // (A case pattern's ($) stays an extglob_pattern, below.)
            bool case_pattern_dollar = n == ')' &&
                                       valid_symbols[EXTGLOB_PATTERN] &&
                                       was_after_case_opener;
            if (valid_symbols[LITERAL_DOLLAR] && !case_pattern_dollar &&
                (lexer->eof(lexer) || iswspace(n) || n == ';' || n == '&' ||
                 n == '|' || n == ')' || n == ']' || n == '}' || n == '%' ||
                 n == '/' || n == ',' || n == '.' || n == ':' || n == '<' ||
                 n == '>' || n == '`' || n == '\\')) {
                lexer->mark_end(lexer);
                lexer->result_symbol = LITERAL_DOLLAR;
                was_just_bare_dollar = scanner->just_returned_bare_dollar =
                    false;
                return true;
            }
            if (valid_symbols[RAW_DOLLAR] &&
                (lexer->lookahead == ':' ||
                 (lexer->lookahead == '?' && !in_string) ||
                 lexer->lookahead == '%' ||
                 (lexer->lookahead == '#' && !in_string) ||
                 (lexer->lookahead == '/' && in_parameter_expansion(scanner)) ||
                 lexer->lookahead == '+' ||
                 (lexer->lookahead == '-' && !in_string) ||
                 lexer->lookahead == '}' || lexer->lookahead == '"' ||
                 iswspace(lexer->lookahead) || lexer->eof(lexer))) {
                lexer->mark_end(lexer);
                lexer->result_symbol = RAW_DOLLAR;
                return true;
            }
            // Case pattern ($) / a|$): a '$' with nothing after it is a
            // literal pattern character.
            if (lexer->lookahead == ')' && valid_symbols[EXTGLOB_PATTERN] &&
                was_after_case_opener) {
                lexer->mark_end(lexer);
                lexer->result_symbol = EXTGLOB_PATTERN;
                return true;
            }
            if (lexer->lookahead != '\"') {
                lexer->mark_end(lexer);
                lexer->result_symbol = BARE_DOLLAR;
                was_just_bare_dollar = scanner->just_returned_bare_dollar =
                    true;
                return true;
            }
        }
    }

    // Must be after BARE_DOLLAR to avoid conflict
    // Handle PEEK_BARE_DOLLAR for concatenation: check if next non-whitespace
    // token is $ without consuming
    if (valid_symbols[PEEK_BARE_DOLLAR] && !in_error_recovery(valid_symbols)) {

        if (lexer->lookahead == '$') {
            lexer->result_symbol = PEEK_BARE_DOLLAR;
            return true;
        }

    }

    // Handle BRACE_START - if we're in parameter expansion context, this is
    // part of ${
    if (valid_symbols[BRACE_START] && !in_error_recovery(valid_symbols)) {
        if (lexer->lookahead == '{') {
            if (was_just_bare_dollar) {
                advance(lexer);
                was_just_bare_dollar = scanner->just_returned_bare_dollar =
                    false;
                lexer->result_symbol = BRACE_START;
                lexer->mark_end(lexer);
                // This is ${...} - increment expansion depth
                enter_context(scanner, CTX_PARAMETER);
                return true;
            }
        }
        // If not after $, we may need to consume spaces, newlines, and
        // backslash-newline continuations
        // (e.g. function body brace on its own line after names)
        skip_wsnl_continuation(lexer);
        if (lexer->lookahead == '{') {
            advance(lexer);
            // Where a function name may stand, `{` starts a block only as a
            // word of its own or an empty block: function {a,b}_x() defines
            // a_x and b_x, function noop {} an empty function.
            if (valid_symbols[FUNCTION_PARENS] && !iswspace(lexer->lookahead) &&
                lexer->lookahead != '}') {
                return false;
            }
            lexer->result_symbol = BRACE_START;
            lexer->mark_end(lexer);
            // `{ ; }` is an empty block: the token takes the `;`, which no
            // statement precedes.
            while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                advance(lexer);
            }
            if (lexer->lookahead == ';') {
                advance(lexer);
                lexer->mark_end(lexer);
            }
            enter_context(scanner, CTX_COMPOUND);
            return true;
        }
    }

    // Alternative after a case-item '|' that is a group:
    // erase|(luks(AddKey|Erase)|isLuks)). saw_pipe_in_case is set by the
    // extglob handler when it stops a value at a top-level '|'. There the
    // '(' can't be the optional opener, so it always starts a group.
    // Same right after the case item's own '(': ((#b)x(*)) has the opener
    // and then a group.
    // A value starting with a bracket class there is read whole as well:
    // ([[:alnum:]]#[" "$TAB]#(\?|)=*) has quotes and $ inside the class.
    // Also directly after another piece of a case pattern (no blank), e.g.
    // after the expansion in (#bi)${~dspat}((19|20)..)[-/]...: in case
    // patterns ( is always a group (zshexpn: qualifiers only exist in
    // filename generation), so this must not become an arithmetic "((".
    bool case_pattern_continues =
        valid_symbols[EXTGLOB_PATTERN] && !valid_symbols[ESAC] &&
        !scan_started_on_blank &&
        get_current_context(scanner) != CTX_ARITHMETIC &&
        get_current_context(scanner) != CTX_TEST;
    if (valid_symbols[EXTGLOB_PATTERN] &&
        (scanner->saw_pipe_in_case || was_after_case_opener) &&
        !valid_symbols[OPENING_PAREN] && !in_error_recovery(valid_symbols) &&
        lexer->lookahead == '[') {
        scanner->saw_pipe_in_case = false;
        lexer->mark_end(lexer);
        if (!scan_bracket_class(lexer)) {
            return false; // unclosed: lexer moved, let the internal lexer try
        }
        return scan_case_pattern_rest(lexer, 0);
    }
    if (valid_symbols[EXTGLOB_PATTERN] &&
        (scanner->saw_pipe_in_case || was_after_case_opener ||
         case_pattern_continues) &&
        (!valid_symbols[OPENING_PAREN] || case_pattern_continues) &&
        !in_error_recovery(valid_symbols) && lexer->lookahead == '(') {
        scanner->saw_pipe_in_case = false;
        if (scan_case_group_pattern(lexer, true)) {
            return true;
        }
        return false; // unclosed: lexer moved, let the internal lexer try
    }

    // Case item that starts with a group: (free|net)bsd*) (a|b):*)
    if (valid_symbols[EXTGLOB_PATTERN] &&
        (valid_symbols[ESAC] || scan_started_on_blank) &&
        valid_symbols[OPENING_PAREN] && !in_error_recovery(valid_symbols)) {
        skip_wsnl(lexer);
        if (lexer->lookahead == '(') {
            if (scan_case_group_pattern(lexer, false)) {
                return true;
            }
            // Opener: same token and context push as the OPENING_PAREN path
            was_just_bare_dollar = scanner->just_returned_bare_dollar = false;
            enter_context(scanner, CTX_COMMAND);
            scanner->after_case_opener = true;
            lexer->result_symbol = OPENING_PAREN;
            return true;
        }
    }

    // Handle OPENING_PAREN after BARE_DOLLAR
    // Inside "..." a '(' is only syntax right after '$' ($( $(( ); otherwise
    // it's string content: "((${x})|)" must not become an arithmetic "((".
    if ((valid_symbols[OPENING_PAREN] || valid_symbols[DOUBLE_OPENING_PAREN] ||
         valid_symbols[ZSH_EXTENDED_GLOB_FLAGS] ||
         valid_symbols[FUNCTION_PARENS]) &&
        !in_error_recovery(valid_symbols) &&
        // A function name never stands in string content, so FUNCTION_PARENS
        // needs no context: a case arm's `)` pops the context of "$(".
        (was_just_bare_dollar || get_current_context(scanner) != CTX_STRING ||
         valid_symbols[FUNCTION_PARENS])) {
        // Blank before the '(' means it starts a word ((#q)foo: flags);
        // directly after pattern text it can be a qualifier (*(#qN)).
        // Earlier handlers may already have skipped the blank, so use the
        // lookahead captured on entry to scan().
        bool paren_after_blank = scan_started_on_blank;
        skip_ws(lexer);
        // If a regex is allowed, only proceed with analysis if a bare_dollar
        // preceedes
        if (lexer->lookahead == '(' &&
            ((valid_symbols[OPENING_PAREN] || valid_symbols[FUNCTION_PARENS] ||
              // for ((, } elif ((, [[ a -gt ((: no single `(` may stand there
              (valid_symbols[DOUBLE_OPENING_PAREN] &&
               !in_parameter_expansion(scanner))) &&
             (was_just_bare_dollar || !valid_symbols[REGEX_NO_SPACE]))) {
            advance(lexer);
            lexer->mark_end(lexer);

            // An empty qualifier list isn't a qualifier: after a name it
            // defines a function.
            if (lexer->lookahead == ')' && valid_symbols[FUNCTION_PARENS]) {
                advance(lexer);
                lexer->mark_end(lexer);
                lexer->result_symbol = FUNCTION_PARENS;
                return true;
            }

            // $a[(i)pat]: try subscript flags. If they don't match, the
            // marked token is still the single '(' and the OPENING_PAREN
            // handling below applies unchanged.
            if (!was_just_bare_dollar &&
                (valid_symbols[SUBSCRIPT_FLAGS] ||
                 valid_symbols[SUBSCRIPT_PATTERN_FLAGS]) &&
                is_subscript_flag_start(lexer->lookahead)) {
                if (scan_subscript_flags(lexer, valid_symbols)) {
                    return true;
                }
                was_just_bare_dollar = scanner->just_returned_bare_dollar =
                    false;
                enter_context(scanner, CTX_COMMAND);
                lexer->result_symbol = OPENING_PAREN;
                return true;
            }

            if (was_just_bare_dollar) {
                if (lexer->lookahead == '(' &&
                    valid_symbols[DOUBLE_OPENING_PAREN]) {
                    advance(lexer);
                    lexer->mark_end(lexer);
                    // This is $((...)) - increment arithmetic depth
                    was_just_bare_dollar = scanner->just_returned_bare_dollar =
                        false;
                    enter_context(scanner, CTX_ARITHMETIC);
                    lexer->result_symbol = DOUBLE_OPENING_PAREN;
                    return true;
                } else if (valid_symbols[OPENING_PAREN]) {
                    // This is $(...) - increment command_depth
                    was_just_bare_dollar = scanner->just_returned_bare_dollar =
                        false;
                    enter_context(scanner, CTX_COMMAND);
                    lexer->result_symbol = OPENING_PAREN;
                    return true;
                }
            } else if (lexer->lookahead == '(' &&
                       valid_symbols[DOUBLE_OPENING_PAREN] &&
                       // [[ a || (( -n $x ) && b ) ]]: inside [[ ]] "((" is
                       // two nested groups, not arithmetic, except after an
                       // operator, where no group may start. Same inside
                       // arithmetic: (( x + ((a == 1) ? b : c) )).
                       (get_current_context(scanner) != CTX_TEST ||
                        !valid_symbols[OPENING_PAREN]) &&
                       get_current_context(scanner) != CTX_ARITHMETIC) {
                advance(lexer);
                lexer->mark_end(lexer);
                // This is ((...)) - increment arithmetic depth
                enter_context(scanner, CTX_ARITHMETIC);
                lexer->result_symbol = DOUBLE_OPENING_PAREN;
                return true;
            } else if ((valid_symbols[OPENING_PAREN] ||
                        valid_symbols[ZSH_EXTENDED_GLOB_FLAGS]) &&
                       !valid_symbols[REGEX_NO_SPACE]) {
                // Handle ZSH_EXTENDED_GLOB_FLAGS - (#flags) patterns
                if (lexer->lookahead == '#' &&
                    valid_symbols[ZSH_EXTENDED_GLOB_FLAGS]) {
                    advance(lexer);
                    // *(#qN): a glob qualifier, not glob flags. The token is
                    // the '(' already marked; zsh_glob_qualifier takes the
                    // rest ('#q' body ')').
                    if (lexer->lookahead == 'q' && !paren_after_blank &&
                        valid_symbols[OPENING_PAREN]) {
                        was_just_bare_dollar =
                            scanner->just_returned_bare_dollar = false;
                        enter_context(scanner, CTX_COMMAND);
                        lexer->result_symbol = OPENING_PAREN;
                        return true;
                    }

                    // Check for valid flag characters
                    bool found_flags = false;
                    while (
                        lexer->lookahead &&
                        (iswalnum(lexer->lookahead) ||
                         lexer->lookahead == '.' || lexer->lookahead == 'i' ||
                         lexer->lookahead == 'q' || lexer->lookahead == 'b' ||
                         lexer->lookahead == 'm' || lexer->lookahead == 'n' ||
                         lexer->lookahead == 's' || lexer->lookahead == 'B' ||
                         lexer->lookahead == 'I' || lexer->lookahead == 'N' ||
                         lexer->lookahead == 'U' || lexer->lookahead == 'X' ||
                         lexer->lookahead == 'c' || lexer->lookahead == 'e' ||
                         lexer->lookahead == 'l' || lexer->lookahead == 'f' ||
                         lexer->lookahead == 'a' || lexer->lookahead == 'C' ||
                         lexer->lookahead == 'o')) {
                        found_flags = true;
                        advance(lexer);
                    }

                    if (found_flags && lexer->lookahead == ')') {
                        advance(lexer);
                        lexer->mark_end(lexer);
                        lexer->result_symbol = ZSH_EXTENDED_GLOB_FLAGS;
                        return true;
                    }

                    // If we get here, it's not a valid glob flags pattern
                    // Reset and let other tokens handle it
                    return false;
                }
                if (valid_symbols[OPENING_PAREN]) {
                    was_just_bare_dollar = scanner->just_returned_bare_dollar =
                        false;
                    lexer->mark_end(lexer);
                    // Inside arithmetic a bare '(' is a grouping paren:
                    // stay in arithmetic ((( (a + b) * c ))).
                    enter_context(scanner,
                                  get_current_context(scanner) == CTX_ARITHMETIC
                                      ? CTX_ARITHMETIC
                                      : CTX_COMMAND);
                    lexer->result_symbol = OPENING_PAREN;
                    return true;
                }
            }
        }
    }

    // In a string "$0 [ -q ]" a '[' after a blank is string content, not a
    // subscript. Earlier handlers may already have skipped the blank, so use
    // the lookahead captured on entry.
    // (TEST_COMMAND_START is never valid inside a real string; requiring
    // that keeps a stale CTX_STRING on the stack from blocking `if [[`.)
    bool bracket_after_blank_in_string =
        scan_started_on_blank && get_current_context(scanner) == CTX_STRING &&
        !valid_symbols[TEST_COMMAND_START];
    if ((valid_symbols[OPENING_BRACKET] || valid_symbols[TEST_COMMAND_START]) &&
        !in_error_recovery(valid_symbols) && !bracket_after_blank_in_string) {
        skip_wsnl(lexer);
        if (lexer->lookahead == '[') {
            advance(lexer);

            if (lexer->lookahead == '[' && valid_symbols[TEST_COMMAND_START]) {
                advance(lexer);
                was_just_bare_dollar = scanner->just_returned_bare_dollar =
                    false;
                lexer->result_symbol = TEST_COMMAND_START;
                lexer->mark_end(lexer);

                // Enter test command context
                enter_context(scanner, CTX_TEST);
                return true;
            } else if (was_just_bare_dollar && valid_symbols[OPENING_BRACKET]) {
                // This is $[
                was_just_bare_dollar = scanner->just_returned_bare_dollar =
                    false;
                lexer->result_symbol = OPENING_BRACKET;
                lexer->mark_end(lexer);

                enter_context(scanner, CTX_ARITHMETIC);
                return true;
            } else if (valid_symbols[OPENING_BRACKET] &&
                       !valid_symbols[REGEX_NO_SPACE]) {
                // This is single [
                was_just_bare_dollar = scanner->just_returned_bare_dollar =
                    false;
                lexer->result_symbol = OPENING_BRACKET;
                lexer->mark_end(lexer);

                // Its own context: subscripts aren't arithmetic expressions
                // (a[foo::bar], a[${x}:${y}]); $[ ... ] stays CTX_ARITHMETIC.
                enter_context(scanner, scan_subscript_key(lexer)
                                           ? CTX_SUBSCRIPT_KEY
                                           : CTX_SUBSCRIPT);
                return true;
            }
        }
    }

    // Handle TEST_COMMAND_END ]]
    if ((valid_symbols[TEST_COMMAND_END] || valid_symbols[CLOSING_BRACKET]) &&
        !in_error_recovery(valid_symbols)) {
        skip_ws(lexer);
        if (lexer->lookahead == ']') {
            advance(lexer);
            if (lexer->lookahead == ']' && valid_symbols[TEST_COMMAND_END]) {
                advance(lexer);
                lexer->result_symbol = TEST_COMMAND_END;
                lexer->mark_end(lexer);

                // Exit test command context. Pop down to (and including)
                // the innermost CTX_TEST: anything above it was leaked
                // inside the [[ ]] (e.g. a string whose opening quote came
                // after a \-newline and bypassed the scanner), and leaving
                // CTX_TEST behind confuses later context checks.
                exit_context_through(scanner, CTX_TEST);
                return true;
            } else if (valid_symbols[CLOSING_BRACKET]) {
                // This is single ]
                was_just_bare_dollar = scanner->just_returned_bare_dollar =
                    false;
                lexer->result_symbol = CLOSING_BRACKET;
                lexer->mark_end(lexer);

                exit_context(scanner);
                return true;
            }

            return false;
        }
    }

    if ((valid_symbols[CLOSING_PAREN] || valid_symbols[CLOSING_DOUBLE_PAREN]) &&
        !in_error_recovery(valid_symbols)) {
        skip_ws_maybe_nl(lexer, valid_symbols);
        enum EscapeResult escape = scan_continuations(lexer, valid_symbols, false);
        if (escape != NO_ESCAPE) {
            return escape == ESCAPED_PAREN;
        }
        if (lexer->lookahead == ')') {
            advance(lexer);

            if (lexer->lookahead == ')' &&
                valid_symbols[CLOSING_DOUBLE_PAREN]) {
                advance(lexer);
                lexer->result_symbol = CLOSING_DOUBLE_PAREN;
                lexer->mark_end(lexer);

                // Exit test command context
                exit_context(scanner);
                return true;
            } else if (valid_symbols[CLOSING_PAREN]) {
                // This is single )
                lexer->result_symbol = CLOSING_PAREN;
                lexer->mark_end(lexer);

                // Exit relevant context

                if (get_current_context(scanner) == CTX_COMMAND) {
                    exit_context(scanner);
                } else if (get_current_context(scanner) == CTX_ARITHMETIC) {
                    exit_context(scanner);
                }
                return true;
            }

            return false;
        }
    }

    // Handle PATTERN_START - emitted after pattern operators in parameter
    // expansions
    if (valid_symbols[PATTERN_START] && !in_error_recovery(valid_symbols)) {
        // Chained substitutions ${x:s/a/b/:s/c/d/}: the first one left us in
        // the substitute context already; emit again and stay there.
        if (get_current_context(scanner) == CTX_PARAMETER_PATTERN_SUBSTITUTE &&
            lexer->lookahead != '}') {
            lexer->result_symbol = PATTERN_START;
            lexer->mark_end(lexer);
            return true;
        }
        if (get_current_context(scanner) == CTX_PARAMETER &&
            lexer->lookahead !=
                '}') { // Don't emit if expansion is about to end

            // Determine pattern context based on what type of pattern we're
            // entering
            exit_context(scanner);
            enter_context(scanner, CTX_PARAMETER_PATTERN_SUBSTITUTE);
            lexer->result_symbol = PATTERN_START;
            lexer->mark_end(lexer);
            return true;
        }
        // $f:s/a/b/ outside ${...}: its own context, popped by the
        // SUBST_END that always ends the modifier.
        if (!in_parameter_expansion(scanner) && lexer->lookahead != '/' &&
            !iswspace(lexer->lookahead) && !lexer->eof(lexer)) {
            // One context per modifier chain ($w:gs/a/b/:gs/c/d/): the
            // chain's single SUBST_END pops it.
            if (get_current_context(scanner) != CTX_MODIFIER_SUBST) {
                enter_context(scanner, CTX_MODIFIER_SUBST);
            }
            lexer->result_symbol = PATTERN_START;
            lexer->mark_end(lexer);
            return true;
        }
    }

    // Handle PATTERN_SUFFIX_START - emitted after pattern operators in
    // parameter expansions
    if (valid_symbols[PATTERN_SUFFIX_START] &&
        !in_error_recovery(valid_symbols)) {
        if (get_current_context(scanner) == CTX_PARAMETER &&
            lexer->lookahead !=
                '}') { // Don't emit if expansion is about to end

            // Determine pattern context based on what type of pattern we're
            // entering % # patterns are suffix/prefix removal

            exit_context(scanner);
            enter_context(scanner, CTX_PARAMETER_PATTERN_SUFFIX);
            lexer->result_symbol = PATTERN_SUFFIX_START;
            lexer->mark_end(lexer);
            return true;
        }
    }

    // Handle hash operations in parameter expansion context
    if (in_parameter_expansion(scanner) && lexer->lookahead == '#' &&
        (valid_symbols[HASH_PATTERN] || valid_symbols[DOUBLE_HASH_PATTERN]) &&
        !in_error_recovery(valid_symbols)) {
        advance(lexer); // consume first #

        if (lexer->lookahead == '#') {
            // Double hash: ##pattern
            if (valid_symbols[DOUBLE_HASH_PATTERN]) {
                advance(lexer); // consume second #
                lexer->result_symbol = DOUBLE_HASH_PATTERN;
                lexer->mark_end(lexer);
                return true;
            }
        } else {
            // Single hash: #pattern
            if (valid_symbols[HASH_PATTERN]) {
                lexer->result_symbol = HASH_PATTERN;
                lexer->mark_end(lexer);
                return true;
            }
        }
        return false;
    }

    // Array operators: ${var[*]} and ${var[@]}
    if ((valid_symbols[ARRAY_STAR_TOKEN] || valid_symbols[ARRAY_AT_TOKEN]) &&
        !in_error_recovery(valid_symbols)) {
        if (lexer->lookahead == '*' && valid_symbols[ARRAY_STAR_TOKEN] &&
            !valid_symbols[REGEX] && !valid_symbols[REGEX_NO_SLASH] &&
            !valid_symbols[REGEX_NO_SPACE]) {
            lexer->result_symbol = ARRAY_STAR_TOKEN;
            advance(lexer);
            lexer->mark_end(lexer);
            return true;
        }
        if (lexer->lookahead == '@' && valid_symbols[ARRAY_AT_TOKEN]) {
            lexer->result_symbol = ARRAY_AT_TOKEN;
            advance(lexer);
            lexer->mark_end(lexer);
            return true;
        }
    }

    if (valid_symbols[EMPTY_VALUE]) {
        if (iswspace(lexer->lookahead) || lexer->eof(lexer) ||
            lexer->lookahead == ';' || lexer->lookahead == '&' ||
            lexer->lookahead == '}') {
            lexer->mark_end(lexer);
            lexer->result_symbol = EMPTY_VALUE;
            return true;
        }
    }

    if ((valid_symbols[HEREDOC_BODY_BEGINNING] ||
         valid_symbols[SIMPLE_HEREDOC_BODY]) &&
        scanner->heredocs.size > 0 &&
        !array_back(&scanner->heredocs)->started &&
        !in_error_recovery(valid_symbols)) {
        return scan_heredoc_content(scanner, lexer, HEREDOC_BODY_BEGINNING,
                                    SIMPLE_HEREDOC_BODY);
    }

    if (valid_symbols[HEREDOC_END] && scanner->heredocs.size > 0) {
        Heredoc *heredoc = array_back(&scanner->heredocs);
        if (scan_heredoc_end_identifier(heredoc, lexer)) {
            trim_heredocs(scanner, scanner->heredocs.size - 1);
            lexer->result_symbol = HEREDOC_END;
            return true;
        }
    }

    if (valid_symbols[HEREDOC_CONTENT] && scanner->heredocs.size > 0 &&
        array_back(&scanner->heredocs)->started &&
        !in_error_recovery(valid_symbols)) {
        return scan_heredoc_content(scanner, lexer, HEREDOC_CONTENT,
                                    HEREDOC_END);
    }

    if (valid_symbols[HEREDOC_START] && !in_error_recovery(valid_symbols) &&
        scanner->heredocs.size > 0) {
        return scan_heredoc_start(array_back(&scanner->heredocs), lexer);
    }

    if (valid_symbols[TEST_OPERATOR] && !valid_symbols[EXPANSION_WORD]) {
        skip_ws(lexer);
        if (lexer->lookahead == '\\') {
            if (valid_symbols[EXTGLOB_PATTERN]) {
                goto extglob_pattern;
            }
            if (valid_symbols[REGEX_NO_SPACE]) {
                goto regex;
            }
            skip(lexer);

            if (lexer->eof(lexer)) {
                return false;
            }

            if (lexer->lookahead == '\r') {
                skip(lexer);
                if (lexer->lookahead == '\n') {
                    skip(lexer);
                }
            } else if (lexer->lookahead == '\n') {
                skip(lexer);
            } else {
                return false;
            }

            while (iswspace(lexer->lookahead)) {
                skip(lexer);
            }
        }

        if (lexer->lookahead == '\n' && !valid_symbols[NEWLINE]) {
            skip(lexer);

            while (iswspace(lexer->lookahead)) {
                skip(lexer);
            }
        }

        if (lexer->lookahead == '-') {
            advance(lexer);

            bool advanced_once = false;
            while (iswalpha(lexer->lookahead)) {
                advanced_once = true;
                advance(lexer);
            }

            if (iswspace(lexer->lookahead) && advanced_once) {
                lexer->mark_end(lexer);
                advance(lexer);
                context_type_t ctx = get_current_context(scanner);
                if (lexer->lookahead == '}' &&
                    (ctx == CTX_PARAMETER ||
                     ctx == CTX_PARAMETER_PATTERN_SUFFIX ||
                     ctx == CTX_PARAMETER_PATTERN_SUBSTITUTE)) {
                    if (valid_symbols[EXPANSION_WORD]) {
                        lexer->mark_end(lexer);
                        lexer->result_symbol = EXPANSION_WORD;
                        return true;
                    }
                    return false;
                }
                lexer->result_symbol = TEST_OPERATOR;
                return true;
            }
            if (iswspace(lexer->lookahead) && valid_symbols[EXTGLOB_PATTERN]) {
                lexer->result_symbol = EXTGLOB_PATTERN;
                return true;
            }
        }

        if (valid_symbols[RAW_DOLLAR] && !in_error_recovery(valid_symbols) &&
            scan_raw_dollar(lexer)) {
            return true;
        }
    }

    if (valid_symbols[SIMPLE_VARIABLE_NAME] &&
        !in_error_recovery(valid_symbols)) {

        skip_ws(lexer);
        if (iswalpha(lexer->lookahead) || lexer->lookahead == '_') {
            int consumed = 0;
            while (iswalnum(lexer->lookahead) || lexer->lookahead == '_') {
                advance(lexer);
                consumed++;
            }

            if (consumed > 0) {
                lexer->mark_end(lexer);
                was_just_bare_dollar = scanner->just_returned_bare_dollar =
                    false;
                note_variable_name(scanner, lexer);
                lexer->result_symbol = SIMPLE_VARIABLE_NAME;
                return true;
            }
        }
    }

    if (valid_symbols[SPECIAL_VARIABLE_NAME] &&
        !in_error_recovery(valid_symbols)) {
        // '*', '@', '?', '!', '#', '-', '$', '0', '_'
        skip_ws(lexer);
        bool in_param_expand = in_parameter_expansion(scanner);
        // ${#} is the argument count and ${##} the length of $#: inside
        // ${...} a '#' directly before '}' is the special parameter. Any
        // other '#' there is the length operator (${#x}, first # of ${##}),
        // left to the grammar's expansion_style.
        if (lexer->lookahead == '#' && in_param_expand) {
            advance(lexer);
            if (lexer->lookahead == '}') {
                lexer->mark_end(lexer);
                was_just_bare_dollar = scanner->just_returned_bare_dollar =
                    false;
                note_variable_name(scanner, lexer);
                lexer->result_symbol = SPECIAL_VARIABLE_NAME;
                return true;
            }
            return false; // lexer moved: only skips handlers for this spot
        }
        if (lexer->lookahead == '*' || lexer->lookahead == '@' ||
            lexer->lookahead == '?' || lexer->lookahead == '-' ||
            (lexer->lookahead == '!' && !in_param_expand) ||
            (lexer->lookahead == '#' && !in_param_expand) ||
            lexer->lookahead == '$' || lexer->lookahead == '_' ||
            iswdigit(lexer->lookahead)) {
            bool was_hash = lexer->lookahead == '#';
            advance(lexer);
            // $#name is the length of name ($#f, $#array), not $# followed
            // by a word: let the grammar's expansion_style '#' take it, as
            // for $+name. (Returning false after the advance only skips the
            // handlers below for this position.)
            // Same for $#* and $#@ (the number of positional parameters).
            if (was_hash && was_just_bare_dollar &&
                (iswalpha(lexer->lookahead) || lexer->lookahead == '_' ||
                 lexer->lookahead == '*' || lexer->lookahead == '@')) {
                return false;
            }
            // Consume additional digits for multi-digit positional params
            // (${10}, ${10:-}, etc.)
            while (iswdigit(lexer->lookahead)) {
                advance(lexer);
            }
            lexer->mark_end(lexer);
            was_just_bare_dollar = scanner->just_returned_bare_dollar = false;
            note_variable_name(scanner, lexer);
            lexer->result_symbol = SPECIAL_VARIABLE_NAME;
            return true;
        }
    }

    if ((valid_symbols[VARIABLE_NAME] || valid_symbols[FILE_DESCRIPTOR] ||
         valid_symbols[HEREDOC_ARROW] || valid_symbols[FUNCTION_NAME]) &&
        !valid_symbols[REGEX_NO_SLASH] && !in_error_recovery(valid_symbols)) {
        for (;;) {
            if ((lexer->lookahead == ' ' || lexer->lookahead == '\t' ||
                 lexer->lookahead == '\r' ||
                 (lexer->lookahead == '\n' && !valid_symbols[NEWLINE])) &&
                !valid_symbols[EXPANSION_WORD] && !valid_symbols[CONCAT]) {
                // Only skip whitespace if CONCAT is not valid
                skip(lexer);
            } else if (lexer->lookahead == '\\') {
                skip(lexer);

                if (lexer->eof(lexer)) {
                    lexer->mark_end(lexer);
                    was_just_bare_dollar = scanner->just_returned_bare_dollar =
                        false;
                    lexer->result_symbol = VARIABLE_NAME;
                    if (in_parameter_expansion(scanner)) {
                        note_variable_name(scanner, lexer);
                    }
                    return true;
                }

                if (lexer->lookahead == '\r') {
                    skip(lexer);
                }
                if (lexer->lookahead == '\n') {
                    skip(lexer);
                } else {
                    if (lexer->lookahead == '\\' &&
                        valid_symbols[EXPANSION_WORD]) {
                        goto expansion_word;
                    }
                    return false;
                }
            } else {
                break;
            }
        }

        // After `function` (no assignment can stand there) a name may
        // start with any character: function plugin-template::main {
        if (valid_symbols[FUNCTION_NAME] && !valid_symbols[VARIABLE_NAME] &&
            lexer->lookahead > 0 && !iswspace(lexer->lookahead) &&
            !(lexer->lookahead < 128 &&
              strchr("'\"`$\\{}[]()<>;&|", lexer->lookahead))) {
            return scan_function_name(lexer, valid_symbols);
        }

        context_type_t ctx = get_current_context(scanner);
        // Allow a single digit (e.g. '0', '1') as a VARIABLE_NAME when
        // immediately followed by '=' or '[' so that assignments like
        // 0=${(%):-%N} are parsed correctly.  Only do this when VARIABLE_NAME
        // is actually valid (not for FILE_DESCRIPTOR or HEREDOC_ARROW paths).
        if (valid_symbols[VARIABLE_NAME] && !valid_symbols[EXPANSION_WORD] &&
            iswdigit(lexer->lookahead)) {
            uint32_t digit = lexer->lookahead;
            lexer->mark_end(lexer);
            advance(lexer);
            if (lexer->lookahead == '=' || lexer->lookahead == '[') {
                lexer->mark_end(lexer);
                (void)digit;
                lexer->result_symbol = VARIABLE_NAME;
                was_just_bare_dollar = scanner->just_returned_bare_dollar =
                    false;
                if (in_parameter_expansion(scanner)) {
                    note_variable_name(scanner, lexer);
                }
                return true;
            }
            if (valid_symbols[FILE_DESCRIPTOR] &&
                (lexer->lookahead == '>' || lexer->lookahead == '<')) {
                lexer->mark_end(lexer);
                lexer->result_symbol = FILE_DESCRIPTOR;
                return true;
            }
            // Digit not followed by = or [ — fall through to let the normal
            // VARIABLE_NAME loop or FILE_DESCRIPTOR handler deal with it.
            // Reset so the rejection block below can work as usual.
        }

        // no '*', '@', '?', '-', '$', '0', '_', '#'
        if (!valid_symbols[EXPANSION_WORD] &&
            (lexer->lookahead == '*' || lexer->lookahead == '@' ||
             lexer->lookahead == '?' || lexer->lookahead == '-' ||
             lexer->lookahead == '0' || lexer->lookahead == '_' ||
             lexer->lookahead == '#' || lexer->lookahead == '$')) {
            lexer->mark_end(lexer);
            advance(lexer);
            if (lexer->lookahead == '=' || lexer->lookahead == '[' ||
                (lexer->lookahead == ':' &&
                 ctx == CTX_SUBSCRIPT) ||
                lexer->lookahead == '-' || lexer->lookahead == '%' ||
                lexer->lookahead == '/') {
                return false;
            }
            if (valid_symbols[EXTGLOB_PATTERN] && iswspace(lexer->lookahead)) {
                lexer->mark_end(lexer);
                lexer->result_symbol = EXTGLOB_PATTERN;
                return true;
            }
        }

        if ((valid_symbols[HEREDOC_ARROW] ||
             valid_symbols[HEREDOC_ARROW_DASH] || valid_symbols[HERESTRING]) &&
            lexer->lookahead == '<') {
            advance(lexer);
            if (lexer->lookahead == '<') {
                advance(lexer);
                if (lexer->lookahead == '-') {
                    advance(lexer);
                    Heredoc heredoc = heredoc_new();
                    heredoc.allows_indent = true;
                    array_push(&scanner->heredocs, heredoc);
                    lexer->result_symbol = HEREDOC_ARROW_DASH;
                } else if (lexer->lookahead == '<') {
                    advance(lexer);
                    lexer->result_symbol = HERESTRING;
                } else if (lexer->lookahead == '=') {
                    return false;
                } else {
                    Heredoc heredoc = heredoc_new();
                    array_push(&scanner->heredocs, heredoc);
                    lexer->result_symbol = HEREDOC_ARROW;
                }
                lexer->mark_end(lexer);
                return true;
            }
            return false;
        }

        bool is_number = true;
        uint32_t private_match = match_private(0, lexer->lookahead);
        if (iswdigit(lexer->lookahead)) {
            advance(lexer);
        } else if (iswalpha(lexer->lookahead) || lexer->lookahead == '_' ||
                   (lexer->lookahead == ':' &&
                    ctx == CTX_SUBSCRIPT)) {
            is_number = false;
            advance(lexer);
        } else {
            if (lexer->lookahead == '{') {
                goto brace_start;
            }
            if (lexer->lookahead == ':' && valid_symbols[FUNCTION_NAME]) {
                return scan_function_name(lexer, valid_symbols);
            }
            if (valid_symbols[EXPANSION_WORD]) {
                goto expansion_word;
            }
            if (valid_symbols[EXTGLOB_PATTERN]) {
                goto extglob_pattern;
            }
            return false;
        }

        for (;;) {
            if (iswalnum(lexer->lookahead) || lexer->lookahead == '_') {
                private_match = match_private(private_match, lexer->lookahead);
            }
            if (iswdigit(lexer->lookahead)) {
                advance(lexer);
            } else if (iswalpha(lexer->lookahead) || lexer->lookahead == '_' ||
                       (lexer->lookahead == ':' &&
                        ctx == CTX_SUBSCRIPT)) {
                is_number = false;
                advance(lexer);
            } else {
                break;
            }
        }

        if (is_number && valid_symbols[FILE_DESCRIPTOR] &&
            (lexer->lookahead == '>' || lexer->lookahead == '<')) {
            lexer->mark_end(lexer);
            lexer->result_symbol = FILE_DESCRIPTOR;
            return true;
        }

        if (valid_symbols[PRIVATE] && private_match == PRIVATE_LENGTH &&
            (lexer->lookahead == ' ' || lexer->lookahead == '\t')) {
            return scan_private(lexer);
        }

        if (valid_symbols[FUNCTION_NAME] && lexer->lookahead == ':') {
            return scan_function_name(lexer, valid_symbols);
        }

        if (valid_symbols[VARIABLE_NAME]) {
            if (lexer->lookahead == '+') {
                lexer->mark_end(lexer);
                advance(lexer);
                context_type_t ctx = get_current_context(scanner);
                if (lexer->lookahead == '=' || lexer->lookahead == ':' ||
                    (ctx == CTX_PARAMETER ||
                     ctx == CTX_PARAMETER_PATTERN_SUFFIX ||
                     ctx == CTX_PARAMETER_PATTERN_SUBSTITUTE)) {
                    lexer->result_symbol = VARIABLE_NAME;
                    was_just_bare_dollar = scanner->just_returned_bare_dollar =
                        false;
                    if (in_parameter_expansion(scanner)) {
                        note_variable_name(scanner, lexer);
                    }
                    return true;
                }
                return false;
            }
            if (lexer->lookahead == '/') {
                return false;
            }
            context_type_t ctx = get_current_context(scanner);
            if (lexer->lookahead == '=' || lexer->lookahead == '[' ||
                lexer->lookahead == '%' ||
                (lexer->lookahead == '#' && !is_number) ||
                lexer->lookahead == '@' ||
                (lexer->lookahead == '-' &&
                 (ctx == CTX_PARAMETER || ctx == CTX_PARAMETER_PATTERN_SUFFIX ||
                  ctx == CTX_PARAMETER_PATTERN_SUBSTITUTE))) {
                lexer->mark_end(lexer);
                lexer->result_symbol = VARIABLE_NAME;
                was_just_bare_dollar = scanner->just_returned_bare_dollar =
                    false;
                if (in_parameter_expansion(scanner)) {
                    note_variable_name(scanner, lexer);
                }
                return true;
            }

            if (lexer->lookahead == '?') {
                lexer->mark_end(lexer);
                advance(lexer);
                lexer->result_symbol = VARIABLE_NAME;
                was_just_bare_dollar = scanner->just_returned_bare_dollar =
                    false;
                if (in_parameter_expansion(scanner)) {
                    note_variable_name(scanner, lexer);
                }
                return iswalpha(lexer->lookahead);
            }
        }

        return false;
    }

    if (valid_symbols[BARE_DOLLAR] && !in_error_recovery(valid_symbols) &&
        scan_raw_dollar(lexer)) {
        return true;
    }

regex:
    if ((valid_symbols[REGEX] || valid_symbols[REGEX_NO_SLASH] ||
         valid_symbols[REGEX_NO_SPACE]) &&
        !in_error_recovery(valid_symbols)) {
        if (valid_symbols[REGEX] || valid_symbols[REGEX_NO_SPACE]) {
            while (iswspace(lexer->lookahead)) {
                skip(lexer);
            }
        }

        if ((lexer->lookahead != '"' && lexer->lookahead != '\'') ||
            ((lexer->lookahead == '$' || lexer->lookahead == '\'') &&
             valid_symbols[REGEX_NO_SLASH]) ||
            (lexer->lookahead == '\'' && valid_symbols[REGEX_NO_SPACE])) {
            typedef struct {
                bool done;
                bool advanced_once;
                bool found_non_alnumdollarunderdash;
                bool last_was_escape;
                bool in_single_quote;
                uint32_t paren_depth;
                uint32_t bracket_depth;
                uint32_t brace_depth;
            } State;

            if (lexer->lookahead == '$' && valid_symbols[REGEX_NO_SLASH]) {
                lexer->mark_end(lexer);
                advance(lexer);
                if (lexer->lookahead == '(') {
                    return false;
                }
            }

            lexer->mark_end(lexer);

            // Inside ${var/pat/repl}, ${var#pat} and ${var%pat} zsh ends the
            // pattern only at an unescaped '/' (substitution) or an
            // unbalanced '}'. A bare ')' or ']' at depth 0 is a literal, as
            // in ${x//[^)]} or ${x//]/_}, so it must not end the token there.
            // Elsewhere (e.g. [[ x =~ (re) ]]) they still terminate.
            bool literal_close = in_pattern_context(scanner);

            // $f:s/a/b outside ${...} is part of one word: a blank or a
            // character that ends a word ends the pattern / replacement.
            bool in_word_subst =
                valid_symbols[REGEX_NO_SLASH] &&
                get_current_context(scanner) == CTX_MODIFIER_SUBST;

            State state = {false, false, false, false, false, 0, 0, 0};
            while (!state.done) {
                if (in_word_subst && !state.in_single_quote &&
                    (lexer->eof(lexer) || iswspace(lexer->lookahead) ||
                     lexer->lookahead == '"' || lexer->lookahead == '`' ||
                     lexer->lookahead == ';' || lexer->lookahead == '|' ||
                     lexer->lookahead == '&' ||
                     (lexer->lookahead == ')' && state.paren_depth == 0))) {
                    lexer->result_symbol = REGEX_NO_SLASH;
                    return state.advanced_once;
                }
                switch (lexer->lookahead) {
                case '\\':
                    state.last_was_escape = true;
                    break;
                case '\0':
                    return false;
                case '(':
                    state.paren_depth++;
                    state.last_was_escape = false;
                    break;
                case '[':
                    state.bracket_depth++;
                    state.last_was_escape = false;
                    break;
                case '{':
                    if (!state.last_was_escape) {
                        state.brace_depth++;
                    }
                    state.last_was_escape = false;
                    break;
                case ')':
                    if (state.paren_depth > 0) {
                        state.paren_depth--;
                    } else if (!literal_close) {
                        state.done = true;
                    }
                    state.last_was_escape = false;
                    break;
                case ']':
                    if (state.bracket_depth > 0) {
                        state.bracket_depth--;
                    } else if (!literal_close) {
                        state.done = true;
                    }
                    state.last_was_escape = false;
                    break;
                case '}':
                    if (state.brace_depth == 0) {
                        state.done = true;
                    }
                    state.brace_depth--;
                    state.last_was_escape = false;
                    break;
                case '\'':
                    // An escaped quote outside quotes is a literal character:
                    // ${w%\'}. (Inside $'\t' the flag can still be set from
                    // the \t, so only outside a quoted string.)
                    if (state.last_was_escape && !state.in_single_quote) {
                        state.last_was_escape = false;
                        break;
                    }
                    // Enter or exit a single-quoted string.
                    if (state.in_single_quote) {
                        state.in_single_quote = false;

                        // Track entering parameter expansion context
                        exit_context(scanner);
                    } else {
                        state.in_single_quote = true;

                        // Track entering parameter expansion context
                        enter_context(scanner, CTX_RAW_STRING);
                    }
                    advance(lexer);
                    lexer->mark_end(lexer);
                    state.advanced_once = true;
                    state.last_was_escape = false;
                    continue;
                default:
                    state.last_was_escape = false;
                    break;
                }

                if (!state.done) {
                    if (valid_symbols[REGEX]) {
                        bool was_space = !state.in_single_quote &&
                                         iswspace(lexer->lookahead);
                        advance(lexer);
                        state.advanced_once = true;
                        if (!was_space || state.paren_depth > 0) {
                            lexer->mark_end(lexer);
                        }
                    } else if (valid_symbols[REGEX_NO_SLASH]) {
                        if (lexer->lookahead == '/') {
                            lexer->mark_end(lexer);
                            lexer->result_symbol = REGEX_NO_SLASH;
                            return state.advanced_once;
                        }
                        if (lexer->lookahead == '\\') {
                            advance(lexer);
                            state.advanced_once = true;
                            if (!lexer->eof(lexer) && lexer->lookahead != '[') {
                                advance(lexer);
                                lexer->mark_end(lexer);
                            }
                        } else {
                            bool was_space = !state.in_single_quote &&
                                             iswspace(lexer->lookahead);
                            advance(lexer);
                            state.advanced_once = true;
                            if (!was_space) {
                                lexer->mark_end(lexer);
                            }
                        }
                    } else if (valid_symbols[REGEX_NO_SPACE]) {
                        if (lexer->lookahead == '\\') {
                            state.found_non_alnumdollarunderdash = true;
                            advance(lexer);
                            if (!lexer->eof(lexer)) {
                                advance(lexer);
                            }
                        } else if (lexer->lookahead == '$') {
                            lexer->mark_end(lexer);
                            advance(lexer);
                            // do not parse a command
                            // substitution
                            if (lexer->lookahead == '(') {
                                return false;
                            }
                            // end $ always means regex, e.g.
                            // 99999999$
                            if (iswspace(lexer->lookahead)) {
                                lexer->result_symbol = REGEX_NO_SPACE;
                                lexer->mark_end(lexer);
                                return true;
                            }
                        } else {
                            bool was_space = !state.in_single_quote &&
                                             iswspace(lexer->lookahead);
                            if (was_space && state.paren_depth == 0) {
                                lexer->mark_end(lexer);
                                lexer->result_symbol = REGEX_NO_SPACE;
                                return state.found_non_alnumdollarunderdash;
                            }
                            if (!iswalnum(lexer->lookahead) &&
                                lexer->lookahead != '$' &&
                                lexer->lookahead != '-' &&
                                lexer->lookahead != '_') {
                                state.found_non_alnumdollarunderdash = true;
                            }
                            advance(lexer);
                        }
                    }
                }
            }

            lexer->result_symbol =
                valid_symbols[REGEX_NO_SLASH]   ? REGEX_NO_SLASH
                : valid_symbols[REGEX_NO_SPACE] ? REGEX_NO_SPACE
                                                : REGEX;
            if (valid_symbols[REGEX] && !state.advanced_once) {

                return false;
            }
            if (valid_symbols[REGEX_NO_SPACE] && !state.advanced_once) {

                return false;
            }
            if (valid_symbols[REGEX_NO_SLASH] && !state.advanced_once) {
                // Never emit a zero-width token: the parser makes no
                // progress and loops forever growing the tree.

                return false;
            }

            return true;
        }
    }

extglob_pattern:
    if (valid_symbols[EXTGLOB_PATTERN] && !in_error_recovery(valid_symbols) &&
        !valid_symbols[REGEX] && !valid_symbols[REGEX_NO_SLASH] &&
        !valid_symbols[REGEX_NO_SPACE] &&
        !in_parameter_expansion(
            scanner) // Don't generate EXTGLOB_PATTERN inside ${...}
    ) {
        // first skip ws, then check for ? * + @ !
        while (iswspace(lexer->lookahead)) {
            skip(lexer);
        }

        if (lexer->lookahead == '?' || lexer->lookahead == '*' ||
            lexer->lookahead == '+' || lexer->lookahead == '@' ||
            lexer->lookahead == '!' || lexer->lookahead == '-' ||
            lexer->lookahead == ')' || lexer->lookahead == '\\' ||
            lexer->lookahead == '.' || lexer->lookahead == '[' ||
            (iswalpha(lexer->lookahead))) {
            if (lexer->lookahead == '\\') {
                advance(lexer);
                if ((iswspace(lexer->lookahead) || lexer->lookahead == '"') &&
                    lexer->lookahead != '\r' && lexer->lookahead != '\n') {
                    advance(lexer);
                } else {
                    return false;
                }
            }

            if (lexer->lookahead == ')' &&
                scanner->last_glob_paren_depth == 0) {
                lexer->mark_end(lexer);
                advance(lexer);

                if (iswspace(lexer->lookahead)) {
                    return false;
                }
            }

            lexer->mark_end(lexer);
            bool was_non_alpha = !iswalpha(lexer->lookahead);
            if (lexer->lookahead != '[') {
                // no esac
                if (lexer->lookahead == 'e') {
                    lexer->mark_end(lexer);
                    advance(lexer);
                    if (lexer->lookahead == 's') {
                        advance(lexer);
                        if (lexer->lookahead == 'a') {
                            advance(lexer);
                            if (lexer->lookahead == 'c') {
                                advance(lexer);
                                if (iswspace(lexer->lookahead)) {
                                    return false;
                                }
                            }
                        }
                    }
                } else {
                    advance(lexer);
                }
            }

            // -\w is just a word, find something else special
            if (lexer->lookahead == '-') {
                lexer->mark_end(lexer);
                advance(lexer);
                while (iswalnum(lexer->lookahead)) {
                    advance(lexer);
                }

                if (lexer->lookahead == ')' || lexer->lookahead == '\\' ||
                    lexer->lookahead == '.') {
                    return false;
                }
                lexer->mark_end(lexer);
            }

            // case item -) or *)
            if (lexer->lookahead == ')' &&
                scanner->last_glob_paren_depth == 0) {
                lexer->mark_end(lexer);
                advance(lexer);
                if (iswspace(lexer->lookahead)) {
                    lexer->result_symbol = EXTGLOB_PATTERN;
                    bool result = scanner->saw_pipe_in_case || was_non_alpha;
                    scanner->saw_pipe_in_case = false;
                    return result;
                }
            }

            if (iswspace(lexer->lookahead)) {
                lexer->mark_end(lexer);
                lexer->result_symbol = EXTGLOB_PATTERN;
                scanner->last_glob_paren_depth = 0;
                return true;
            }

            if (lexer->lookahead == '$') {
                lexer->mark_end(lexer);
                advance(lexer);
                if (lexer->lookahead == '{' || lexer->lookahead == '(') {
                    lexer->result_symbol = EXTGLOB_PATTERN;
                    return true;
                }
            }

            if (lexer->lookahead == '|') {
                lexer->mark_end(lexer);
                advance(lexer);
                scanner->saw_pipe_in_case = true;
                lexer->result_symbol = EXTGLOB_PATTERN;
                return true;
            }

            if (!iswalnum(lexer->lookahead) && lexer->lookahead != '(' &&
                lexer->lookahead != '"' && lexer->lookahead != '[' &&
                lexer->lookahead != '?' && lexer->lookahead != '/' &&
                lexer->lookahead != '\\' && lexer->lookahead != '_' &&
                lexer->lookahead != '*') {
                return false;
            }

            typedef struct {
                bool done;
                bool saw_non_alphadot;
                uint32_t paren_depth;
                uint32_t bracket_depth;
                uint32_t brace_depth;
            } State;

            State state = {false, was_non_alpha, scanner->last_glob_paren_depth,
                           0, 0};
            uint32_t start_col = lexer->get_column(lexer);
            while (!state.done) {
                // A quote outside any group or bracket class ends the piece
                // (quoted text is its own node: (?*' '*)). Inside one the
                // quoted text belongs to the pattern, and its brackets are
                // literal: ["([{"] and *('`'|['<>=$']'(')*).
                if (lexer->lookahead == '\'' || lexer->lookahead == '"') {
                    if (state.bracket_depth == 0 && state.paren_depth == 0) {
                        lexer->mark_end(lexer);
                        if (lexer->get_column(lexer) == start_col) {
                            return false;
                        }
                        lexer->result_symbol = EXTGLOB_PATTERN;
                        return true;
                    }
                    if (!scan_quoted_pattern_text(lexer, false)) return false;
                    state.saw_non_alphadot = true;
                    lexer->mark_end(lexer);
                    continue;
                }
                switch (lexer->lookahead) {
                case '\0':
                    return false;
                case '(':
                    state.paren_depth++;
                    break;
                case '[':
                    state.bracket_depth++;
                    break;
                case '{':
                    state.brace_depth++;
                    break;
                case ')':
                    if (state.paren_depth == 0) {
                        state.done = true;
                    }
                    state.paren_depth--;
                    break;
                case ']':
                    if (state.bracket_depth == 0) {
                        state.done = true;
                    }
                    state.bracket_depth--;
                    break;
                case '}':
                    if (state.brace_depth == 0) {
                        state.done = true;
                    }
                    state.brace_depth--;
                    break;
                }

                if (lexer->lookahead == '|') {
                    lexer->mark_end(lexer);
                    advance(lexer);
                    if (state.paren_depth == 0 && state.bracket_depth == 0 &&
                        state.brace_depth == 0) {
                        scanner->saw_pipe_in_case = true;
                        lexer->result_symbol = EXTGLOB_PATTERN;
                        return true;
                    }
                    state.saw_non_alphadot = true;
                    // Re-examine the character after '|' from the top: a
                    // ')' there (empty alternative, *(no|)keep*) must still
                    // close the group.
                    continue;
                }

                if (!state.done) {
                    bool was_space = iswspace(lexer->lookahead);
                    if (lexer->lookahead == '$') {
                        lexer->mark_end(lexer);
                        if (!iswalpha(lexer->lookahead) &&
                            lexer->lookahead != '.' &&
                            lexer->lookahead != '\\') {
                            state.saw_non_alphadot = true;
                        }
                        advance(lexer);
                        if (lexer->lookahead == '(' ||
                            lexer->lookahead == '{') {
                            lexer->result_symbol = EXTGLOB_PATTERN;
                            scanner->last_glob_paren_depth = state.paren_depth;
                            return state.saw_non_alphadot;
                        }
                        if (lexer->lookahead == '\'' &&
                            (state.bracket_depth > 0 || state.paren_depth > 0)) {
                            if (!scan_quoted_pattern_text(lexer, true)) {
                                return false;
                            }
                            lexer->mark_end(lexer);
                            continue;
                        }
                    }
                    if (was_space) {
                        lexer->mark_end(lexer);
                        lexer->result_symbol = EXTGLOB_PATTERN;
                        scanner->last_glob_paren_depth = 0;
                        return state.saw_non_alphadot;
                    }
                    if (lexer->lookahead == '"') {
                        lexer->mark_end(lexer);
                        lexer->result_symbol = EXTGLOB_PATTERN;
                        scanner->last_glob_paren_depth = 0;
                        return state.saw_non_alphadot;
                    }
                    if (lexer->lookahead == '\\') {
                        if (!iswalpha(lexer->lookahead) &&
                            lexer->lookahead != '.' &&
                            lexer->lookahead != '\\') {
                            state.saw_non_alphadot = true;
                        }
                        advance(lexer);
                        if (iswspace(lexer->lookahead) ||
                            lexer->lookahead == '"' ||
                            lexer->lookahead == '\'') {
                            advance(lexer);
                        }
                    } else {
                        if (!iswalpha(lexer->lookahead) &&
                            lexer->lookahead != '.' &&
                            lexer->lookahead != '\\') {
                            state.saw_non_alphadot = true;
                        }
                        advance(lexer);
                    }
                    if (!was_space) {
                        lexer->mark_end(lexer);
                    }
                }
            }

            lexer->result_symbol = EXTGLOB_PATTERN;
            scanner->last_glob_paren_depth = 0;
            bool result = state.saw_non_alphadot || scanner->saw_pipe_in_case;
            scanner->saw_pipe_in_case = false;
            return result;
        }
        scanner->last_glob_paren_depth = 0;
        return false;
    }

expansion_word:
    if (valid_symbols[EXPANSION_WORD]) {
        // If we just returned a variable name and encounter # or %,
        // don't consume them as expansion word - let them be operator tokens
        if (was_just_variable_name &&
            (lexer->lookahead == '#' || lexer->lookahead == '%')) {
            return false;
        }
        bool advanced_once = false;
        bool advance_once_space = false;
        for (;;) {
            if (lexer->lookahead == '\"') {
                return false;
            }
            if (lexer->lookahead == '$') {
                lexer->mark_end(lexer);
                advance(lexer);
                if (lexer->lookahead == '{' || lexer->lookahead == '(' ||
                    lexer->lookahead == '\'' || iswalnum(lexer->lookahead)) {
                    lexer->result_symbol = EXPANSION_WORD;
                    return true;
                }
                advanced_once = true;
            }

            if (lexer->lookahead == '/' &&
                should_stop_at_pattern_slash(scanner)) {
                lexer->mark_end(lexer);
                lexer->result_symbol = EXPANSION_WORD;
                return true;
            }

            if (lexer->lookahead == '}' && in_parameter_expansion(scanner)) {
                lexer->mark_end(lexer);
                lexer->result_symbol = EXPANSION_WORD;
                return true;
            }

            if (lexer->lookahead == '(' &&
                !(advanced_once || advance_once_space)) {
                lexer->mark_end(lexer);
                advance(lexer);
                while (lexer->lookahead != ')' && !lexer->eof(lexer)) {
                    if (lexer->lookahead == '$') {
                        lexer->mark_end(lexer);
                        advance(lexer);
                        if (lexer->lookahead == '{' ||
                            lexer->lookahead == '(' ||
                            lexer->lookahead == '\'' ||
                            iswalnum(lexer->lookahead)) {
                            lexer->result_symbol = EXPANSION_WORD;
                            return true;
                        }
                        advanced_once = true;
                    } else {

                        // In parameter expansion, handle subscript boundaries
                        // and operators properly
                        if (in_parameter_expansion(scanner)) {
                            if (lexer->lookahead == ']') {
                                // Stop at ] to let it be handled as subscript
                                // terminator
                                lexer->mark_end(lexer);
                                lexer->result_symbol = EXPANSION_WORD;
                                return true;
                            }
                            if (lexer->lookahead == '#' ||
                                lexer->lookahead == '%') {
                                // Stop at operators to let them be handled
                                // separately
                                lexer->mark_end(lexer);
                                lexer->result_symbol = EXPANSION_WORD;
                                return true;
                            }
                            if (lexer->lookahead == ':') {
                                // Stop at colon to let it be handled separately
                                // for colon-based operations
                                lexer->mark_end(lexer);
                                lexer->result_symbol = EXPANSION_WORD;
                                return true;
                            }
                        }
                        advanced_once =
                            advanced_once || !iswspace(lexer->lookahead);
                        advance_once_space =
                            advance_once_space || iswspace(lexer->lookahead);
                        advance(lexer);
                    }
                }
                lexer->mark_end(lexer);
                if (lexer->lookahead == ')') {
                    advanced_once = true;
                    advance(lexer);
                    lexer->mark_end(lexer);
                } else {
                    return false;
                }
            }

            if (lexer->lookahead == '\'') {
                return false;
            }

            if (lexer->eof(lexer)) {
                return false;
            }

            // In parameter expansion, handle subscript boundaries and operators
            // properly
            if (in_parameter_expansion(scanner)) {
                if (lexer->lookahead == ']') {
                    // Stop at ] to let it be handled as subscript terminator
                    lexer->mark_end(lexer);
                    lexer->result_symbol = EXPANSION_WORD;
                    return true;
                }
                if (lexer->lookahead == '#' || lexer->lookahead == '%' ||
                    lexer->lookahead == '/') {
                    context_type_t ctx = get_current_context(scanner);
                    if (lexer->lookahead == '/' &&
                        ctx == CTX_PARAMETER_PATTERN_SUBSTITUTE &&
                        !advanced_once) {
                        // Stop at operators to let them be handled separately
                        lexer->mark_end(lexer);
                        lexer->result_symbol = EXPANSION_WORD;
                        return true;
                    }
                }
            }

            advanced_once = advanced_once || !iswspace(lexer->lookahead);
            advance_once_space =
                advance_once_space || iswspace(lexer->lookahead);
            advance(lexer);
        }
    }

// This handles ranges in braces
brace_start:
    if (valid_symbols[BRACE_EXPR_START] && !in_error_recovery(valid_symbols)) {
        skip_ws(lexer);

        if (lexer->lookahead == '{') {
            advance(lexer);
            lexer->mark_end(lexer);

            while (lexer->lookahead >= '0' && lexer->lookahead <= '9') {
                advance(lexer);
            }

            if (lexer->lookahead != '.') {
                return false;
            }
            advance(lexer);

            if (lexer->lookahead != '.') {
                return false;
            }
            advance(lexer);

            while (lexer->lookahead >= '0' && lexer->lookahead <= '9') {
                advance(lexer);
            }

            if (lexer->lookahead != '}') {
                return false;
            }

            enter_context(scanner, CTX_BRACE_EXPANSION);
            lexer->result_symbol = BRACE_EXPR_START;
            return true;
        }
    }

    // ${x:fs#a#b#}: a modifier start no handler above took.
    if (valid_symbols[MODIFIER_OTHER] && !in_error_recovery(valid_symbols) &&
        lexer->lookahead == ':') {
        lexer->mark_end(lexer);
        advance(lexer);
        return scan_modifier_other(lexer);
    }

    return false;
}

void *tree_sitter_zsh_external_scanner_create(void) {
    Scanner *scanner = ts_calloc(1, sizeof(Scanner));
    array_init(&scanner->heredocs);
    array_init(&scanner->context_stack);
    return scanner;
}

bool tree_sitter_zsh_external_scanner_scan(void *payload, TSLexer *lexer,
                                           const bool *valid_symbols) {
    Scanner *scanner = (Scanner *)payload;
    return scan(scanner, lexer, valid_symbols);
}

unsigned tree_sitter_zsh_external_scanner_serialize(void *payload,
                                                    char *state) {
    Scanner *scanner = (Scanner *)payload;
    return serialize(scanner, state);
}

void tree_sitter_zsh_external_scanner_deserialize(void *payload,
                                                  const char *state,
                                                  unsigned length) {
    Scanner *scanner = (Scanner *)payload;
    deserialize(scanner, state, length);
}

void tree_sitter_zsh_external_scanner_destroy(void *payload) {
    Scanner *scanner = (Scanner *)payload;
    trim_heredocs(scanner, 0);
    array_delete(&scanner->heredocs);
    array_delete(&scanner->context_stack);
    ts_free(scanner);
}
