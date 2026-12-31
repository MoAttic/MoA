// Splits a source into tokens.
#include "syntax.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static const char *const WORDS[] = {
    "as", "break", "const", "continue", "else",   "enum", "false",  "fn",   "for", "if",
    "in", "let",   "match", "return",   "self",   "struct", "true", "use",  "var", "while",
};
static_assert(sizeof WORDS / sizeof *WORDS == WORD_WHILE - WORD_AS + 1);

// A longer mark stands before each mark it starts with.
static const char *const MARKS[] = {
    "<<=", ">>=", "::", "->", "..", "||", "&&", "==", "!=", "<=", ">=", "<<", ">>", "+=", "-=",
    "*=",  "/=",  "%=", "&=", "|=", "^=", "<",  ">",  "=",  "+",  "-",  "*",  "/",  "%",  "&",
    "|",   "^",   "!",  "~",  ".",  ",",  ":",  ";",  "(",  ")",  "[",  "]",  "{",  "}",
};
static_assert(sizeof MARKS / sizeof *MARKS == MARK_CLOSE_BLOCK - MARK_SHL_SET + 1);

typedef struct {
    const Report *report;
    Text source;
    uint32_t at;
    uint32_t line;
    size_t open; // ( and [ that are not closed
    Token *tokens;
    size_t count;
} Lexer;

static uint32_t column_of(Text source, uint32_t at) {
    uint32_t column = 1;
    for (uint32_t i = at; i > 0 && source.at[i - 1] != '\n'; i--) {
        column += ((unsigned char)source.at[i - 1] & 0xC0U) != 0x80U;
    }
    return column;
}

bool report(const Report *to, int code, Range range, const char *format, ...) {
    Diagnostics *out = to->out;
    if (out->count == out->room) {
        const size_t room = 2 * out->room + 16;
        Diagnostic *items = arena_take(to->arena, room, sizeof *items);
        if (out->count > 0) {
            memcpy(items, out->items, out->count * sizeof *items);
        }
        out->items = items;
        out->room = room;
    }
    va_list values;
    va_start(values, format);
    char text[512];
    (void)vsnprintf(text, sizeof text, format, values);
    va_end(values);
    uint32_t end_line = range.line;
    for (uint32_t i = range.at; i < range.end; i++) {
        end_line += to->source.at[i] == '\n';
    }
    out->items[out->count++] = (Diagnostic){
        .code = code,
        .line = range.line,
        .column = column_of(to->source, range.at),
        .end_line = end_line,
        .end_column = column_of(to->source, range.end),
        .text = text_copy(to->arena, text_of(text)),
    };
    return false;
}

static char peek(const Lexer *lexer, uint32_t ahead) {
    return lexer->at + ahead < lexer->source.size ? lexer->source.at[lexer->at + ahead] : '\0';
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static unsigned digit_value(char c) {
    if (is_digit(c)) {
        return (unsigned)(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return (unsigned)(c - 'a') + 10;
    }
    return c >= 'A' && c <= 'F' ? (unsigned)(c - 'A') + 10 : 99;
}

static Range range_from(const Lexer *lexer, uint32_t start) {
    return (Range){start, lexer->at, lexer->line};
}

static void add(Lexer *lexer, TokenKind kind, uint32_t start) {
    lexer->tokens[lexer->count++] =
        (Token){kind, range_from(lexer, start), {lexer->source.at + start, lexer->at - start}};
}

static void end_line(Lexer *lexer) {
    if (lexer->open > 0 || lexer->count == 0) {
        return;
    }
    const TokenKind last = lexer->tokens[lexer->count - 1].kind;
    if ((last >= TOKEN_IDENT && last <= TOKEN_STRING) || last == WORD_SELF || last == WORD_TRUE ||
        last == WORD_FALSE || last == WORD_BREAK || last == WORD_CONTINUE || last == WORD_RETURN ||
        last == MARK_CLOSE || last == MARK_CLOSE_INDEX || last == MARK_CLOSE_BLOCK) {
        add(lexer, TOKEN_NEWLINE, lexer->at);
    }
}

// Digits of a base with single _ between them. Gives false when there is none or a _ is misplaced.
static bool skip_digits(Lexer *lexer, unsigned base) {
    if (digit_value(peek(lexer, 0)) >= base) {
        return false;
    }
    while (digit_value(peek(lexer, 0)) < base || (peek(lexer, 0) == '_' && digit_value(peek(lexer, 1)) < base)) {
        lexer->at++;
    }
    return true;
}

static bool lex_number(Lexer *lexer) {
    const uint32_t start = lexer->at;
    TokenKind kind = TOKEN_INT;
    const char second = peek(lexer, 1);
    bool valid = true;
    if (peek(lexer, 0) == '0' && (second == 'x' || second == 'b')) {
        lexer->at += 2;
        valid = skip_digits(lexer, second == 'x' ? 16 : 2);
    } else {
        valid = skip_digits(lexer, 10);
        const bool zero = lexer->source.at[start] == '0' && lexer->at > start + 1;
        if (peek(lexer, 0) == '.' && is_digit(peek(lexer, 1))) {
            kind = TOKEN_FLOAT;
            lexer->at++;
            valid = skip_digits(lexer, 10);
            const bool sign = peek(lexer, 1) == '+' || peek(lexer, 1) == '-';
            if ((peek(lexer, 0) == 'e' || peek(lexer, 0) == 'E') && is_digit(peek(lexer, sign ? 2 : 1))) {
                lexer->at += sign ? 2 : 1;
                while (is_digit(peek(lexer, 0))) {
                    lexer->at++;
                }
            }
        } else if (zero) {
            return report(lexer->report, 1003, range_from(lexer, start), "a decimal integer starts with 0");
        }
    }
    if (!valid || is_letter(peek(lexer, 0)) || is_digit(peek(lexer, 0))) {
        while (is_letter(peek(lexer, 0)) || is_digit(peek(lexer, 0))) {
            lexer->at++;
        }
        return report(lexer->report, 1003, range_from(lexer, start), "a malformed number");
    }
    add(lexer, kind, start);
    return true;
}

static bool lex_string(Lexer *lexer) {
    const uint32_t start = lexer->at++;
    while (peek(lexer, 0) != '"') {
        const char c = peek(lexer, 0);
        if (c == '\n' || c == '\r' || lexer->at >= lexer->source.size) {
            return report(lexer->report, 1002, range_from(lexer, start), "a string has no end on its line");
        }
        if (c != '\\') {
            lexer->at++;
            continue;
        }
        const uint32_t escape = lexer->at++;
        const char next = peek(lexer, 0);
        lexer->at++;
        if (next == 'n' || next == 't' || next == '\\' || next == '"') {
            continue;
        }
        bool valid = next == 'u' && peek(lexer, 0) == '{';
        uint32_t code = 0;
        lexer->at += valid;
        const uint32_t digits = lexer->at;
        while (valid && digit_value(peek(lexer, 0)) < 16) {
            code = code < 0x110000U ? code * 16 + digit_value(peek(lexer, 0)) : code;
            lexer->at++;
        }
        valid = valid && lexer->at > digits && peek(lexer, 0) == '}' && code < 0x110000U &&
                !(code >= 0xD800U && code < 0xE000U);
        if (!valid) {
            return report(lexer->report, 1001, (Range){escape, escape + 1, lexer->line}, "an unknown escape in a string");
        }
        lexer->at++;
    }
    lexer->at++;
    add(lexer, TOKEN_STRING, start);
    return true;
}

static bool lex_block_comment(Lexer *lexer) {
    const Range opening = {lexer->at, lexer->at + 2, lexer->line};
    lexer->at += 2;
    while (peek(lexer, 0) != '*' || peek(lexer, 1) != '/') {
        if (lexer->at >= lexer->source.size) {
            return report(lexer->report, 1002, opening, "a comment has no end");
        }
        lexer->line += peek(lexer, 0) == '\n';
        lexer->at++;
    }
    lexer->at += 2;
    if (lexer->line > opening.line) {
        // The line end belongs to the line on which the comment began.
        const uint32_t line = lexer->line;
        lexer->line = opening.line;
        end_line(lexer);
        lexer->line = line;
    }
    return true;
}

static void lex_name(Lexer *lexer) {
    const uint32_t start = lexer->at;
    while (is_letter(peek(lexer, 0)) || is_digit(peek(lexer, 0))) {
        lexer->at++;
    }
    const Text name = {lexer->source.at + start, lexer->at - start};
    TokenKind kind = TOKEN_IDENT;
    for (int i = 0; i < (int)(sizeof WORDS / sizeof *WORDS); i++) {
        if (text_is(name, WORDS[i])) {
            kind = (TokenKind)((int)WORD_AS + i);
        }
    }
    add(lexer, kind, start);
}

static bool lex_mark(Lexer *lexer) {
    const uint32_t start = lexer->at;
    for (int i = 0; i < (int)(sizeof MARKS / sizeof *MARKS); i++) {
        const size_t size = strlen(MARKS[i]);
        if (lexer->source.size - start < size || memcmp(lexer->source.at + start, MARKS[i], size) != 0) {
            continue;
        }
        const TokenKind kind = (TokenKind)((int)MARK_SHL_SET + i);
        if (kind == MARK_OPEN || kind == MARK_OPEN_INDEX) {
            lexer->open++;
        } else if ((kind == MARK_CLOSE || kind == MARK_CLOSE_INDEX) && lexer->open > 0) {
            lexer->open--;
        }
        lexer->at += (uint32_t)size;
        add(lexer, kind, start);
        return true;
    }
    return report(lexer->report, 1001, (Range){start, start + 1, lexer->line}, "the byte 0x%02X starts no token",
                  (unsigned)(unsigned char)lexer->source.at[start]);
}

static bool lex_next(Lexer *lexer) {
    const char c = peek(lexer, 0);
    if (c == '\n') {
        end_line(lexer);
        lexer->line++;
        lexer->at++;
        return true;
    }
    if (c == ' ' || c == '\t' || (c == '\r' && peek(lexer, 1) == '\n')) {
        lexer->at++;
        return true;
    }
    if (c == '/' && peek(lexer, 1) == '/') {
        while (lexer->at < lexer->source.size && peek(lexer, 0) != '\n') {
            lexer->at++;
        }
        return true;
    }
    if (c == '/' && peek(lexer, 1) == '*') {
        return lex_block_comment(lexer);
    }
    if (is_digit(c)) {
        return lex_number(lexer);
    }
    if (is_letter(c)) {
        lex_name(lexer);
        return true;
    }
    return c == '"' ? lex_string(lexer) : lex_mark(lexer);
}

bool lex(const Report *to, Token **out, size_t *count) {
    enum { MAX_SOURCE = 1 << 24 };
    const Text source = to->source;
    if (source.size > MAX_SOURCE) {
        return report(to, 1001, (Range){0, 0, 1}, "the file is larger than 16 MiB");
    }
    // A token takes a byte or more and a line end follows a token.
    Lexer lexer = {.report = to,
                   .source = source,
                   .line = 1,
                   .tokens = arena_take(to->arena, 2 * source.size + 2, sizeof(Token))};
    while (lexer.at < source.size) {
        if (!lex_next(&lexer)) {
            return false;
        }
    }
    lexer.open = 0;
    end_line(&lexer);
    add(&lexer, TOKEN_END, lexer.at);
    *out = lexer.tokens;
    *count = lexer.count;
    return true;
}
