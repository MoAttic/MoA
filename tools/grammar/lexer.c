// Splits a source into tokens by the token rules of the page, and writes those rules as patterns.
#include "internal.h"

#include <ctype.h>
#include <stdint.h>

// The character classes that the token rules use by name.
static const struct {
    const char *name;
    const char *pattern;
} CLASSES[] = {
    {"Letter", "[A-Za-z]"},           {"Digit", "[0-9]"}, {"HexDigit", "[0-9A-Fa-f]"}, {"BinDigit", "[01]"},
    {"Character", "[^\"\\\\\\r\\n]"},
};

// Rule 1 of "Line ends" on the page. Names and literals end a line too.
static const char *const LINE_ENDERS[] = {"self", "true", "false", "break", "continue", "return", ")", "]", "}"};

static const size_t NO_MATCH = SIZE_MAX;

static const char *class_pattern(Span name) {
    for (size_t i = 0; i < sizeof CLASSES / sizeof *CLASSES; i++) {
        if (span_is(name, CLASSES[i].name)) {
            return CLASSES[i].pattern;
        }
    }
    return nullptr;
}

static bool in_class(Span name, char c) {
    const unsigned char byte = (unsigned char)c;
    if (span_is(name, "Letter")) {
        return byte < 0x80 && isalpha(byte) != 0;
    }
    if (span_is(name, "Digit")) {
        return byte >= '0' && byte <= '9';
    }
    if (span_is(name, "HexDigit")) {
        return byte < 0x80 && isxdigit(byte) != 0;
    }
    if (span_is(name, "BinDigit")) {
        return byte == '0' || byte == '1';
    }
    return byte != '"' && byte != '\\' && byte != '\r' && byte != '\n';
}

bool token_names_known(const Rules *rules, const Node *node, Refusal *why) {
    for (; node != nullptr; node = node->next) {
        if (node->kind == NODE_NAME && class_pattern(node->text) == nullptr &&
            find_rule(rules, node->text) == nullptr) {
            return refuse(why, 0, "a token rule uses the undefined %.*s", (int)node->text.size, node->text.at);
        }
        if (!token_names_known(rules, node->first, why)) {
            return false;
        }
    }
    return true;
}

static size_t match(const Grammar *grammar, const Node *node, Span source, size_t at);

static size_t match_parts(const Grammar *grammar, const Node *part, Span source, size_t at) {
    for (; part != nullptr && at != NO_MATCH; part = part->next) {
        at = match(grammar, part, source, at);
    }
    return at;
}

// Where the longest match of a token rule ends. A part of a rule never gives a character back.
static size_t match(const Grammar *grammar, const Node *node, Span source, size_t at) {
    size_t best = NO_MATCH;
    switch (node->kind) {
    case NODE_TEXT:
        if (source.size - at >= node->text.size && memcmp(source.at + at, node->text.at, node->text.size) == 0) {
            return at + node->text.size;
        }
        return NO_MATCH;
    case NODE_NAME:
        if (class_pattern(node->text) != nullptr) {
            return at < source.size && in_class(node->text, source.at[at]) ? at + 1 : NO_MATCH;
        }
        return match(grammar, find_rule(&grammar->token_rules, node->text)->body, source, at);
    case NODE_CHOICE:
        for (const Node *option = node->first; option != nullptr; option = option->next) {
            const size_t end = match(grammar, option, source, at);
            best = end != NO_MATCH && (best == NO_MATCH || end > best) ? end : best;
        }
        return best;
    case NODE_SEQUENCE:
        return match_parts(grammar, node->first, source, at);
    case NODE_OPTION:
        best = match(grammar, node->first, source, at);
        return best == NO_MATCH ? at : best;
    case NODE_REPEAT:
        while ((best = match(grammar, node->first, source, at)) != NO_MATCH && best > at) {
            at = best;
        }
        return at;
    }
    return NO_MATCH;
}

typedef struct {
    const Grammar *grammar;
    Span source;
    size_t at;
    size_t line;
    size_t open; // ( and [ that are not closed
    Tokens *out;
    Refusal *why;
} Lexer;

static Token longest_token(const Lexer *lexer) {
    static const struct {
        const char *name;
        TokenKind kind;
    } KINDS[] = {{"Ident", TOKEN_IDENT}, {"IntLit", TOKEN_INT}, {"FloatLit", TOKEN_FLOAT}, {"StringLit", TOKEN_STRING}};
    Token best = {.text = {lexer->source.at + lexer->at, 0}, .line = lexer->line};
    for (size_t i = 0; i < sizeof KINDS / sizeof *KINDS; i++) {
        const Rule *rule = find_rule(&lexer->grammar->token_rules, (Span){KINDS[i].name, strlen(KINDS[i].name)});
        const size_t end = match(lexer->grammar, rule->body, lexer->source, lexer->at);
        if (end != NO_MATCH && end - lexer->at > best.text.size) {
            best.kind = KINDS[i].kind;
            best.text.size = end - lexer->at;
        }
    }
    const Words *marks = &lexer->grammar->marks;
    for (size_t i = 0; i < marks->count; i++) {
        const Span mark = marks->items[i];
        if (mark.size > best.text.size && mark.size <= lexer->source.size - lexer->at &&
            memcmp(best.text.at, mark.at, mark.size) == 0) {
            best.kind = TOKEN_MARK;
            best.text.size = mark.size;
        }
    }
    if (best.kind == TOKEN_IDENT && words_hold(&lexer->grammar->reserved, best.text)) {
        best.kind = TOKEN_WORD;
    }
    return best;
}

static void end_line(const Lexer *lexer) {
    Tokens *out = lexer->out;
    if (lexer->open > 0 || out->count == 0) {
        return;
    }
    const Token last = out->items[out->count - 1];
    bool ends =
        last.kind == TOKEN_IDENT || last.kind == TOKEN_INT || last.kind == TOKEN_FLOAT || last.kind == TOKEN_STRING;
    for (size_t i = 0; !ends && i < sizeof LINE_ENDERS / sizeof *LINE_ENDERS; i++) {
        ends = span_is(last.text, LINE_ENDERS[i]);
    }
    if (ends) {
        out->items[out->count++] = (Token){TOKEN_LINE_END, {last.text.at + last.text.size, 0}, last.line};
    }
}

static bool skip_block_comment(Lexer *lexer) {
    const size_t start = lexer->line;
    lexer->at += 2;
    while (lexer->source.size - lexer->at >= 2 && memcmp(lexer->source.at + lexer->at, "*/", 2) != 0) {
        lexer->line += lexer->source.at[lexer->at] == '\n';
        lexer->at++;
    }
    if (lexer->source.size - lexer->at < 2) {
        return refuse(lexer->why, start, "a block comment has no end");
    }
    lexer->at += 2;
    if (lexer->line > start) {
        end_line(lexer);
    }
    return true;
}

static bool take_token(Lexer *lexer) {
    const Token token = longest_token(lexer);
    const char *text = token.text.at;
    const size_t end = lexer->at + token.text.size;
    if (token.text.size == 0) {
        return refuse(lexer->why, lexer->line, "the byte 0x%02X starts no token", (unsigned)(unsigned char)*text);
    }
    if (token.kind == TOKEN_INT || token.kind == TOKEN_FLOAT) {
        if (end < lexer->source.size &&
            (isalnum((unsigned char)text[token.text.size]) != 0 || text[token.text.size] == '_')) {
            return refuse(lexer->why, lexer->line, "a letter follows a number");
        }
        if (token.kind == TOKEN_INT && token.text.size > 1 && text[0] == '0' &&
            (text[1] == '_' || isdigit((unsigned char)text[1]) != 0)) {
            return refuse(lexer->why, lexer->line, "a decimal integer starts with 0");
        }
    }
    if (span_is(token.text, "(") || span_is(token.text, "[")) {
        lexer->open++;
    } else if ((span_is(token.text, ")") || span_is(token.text, "]")) && lexer->open > 0) {
        lexer->open--;
    }
    lexer->out->items[lexer->out->count++] = token;
    lexer->at = end;
    return true;
}

bool grammar_tokens(const Grammar *grammar, Arena *arena, Span source, Tokens *out, Refusal *why) {
    // A token takes a byte or more, and a line end follows a token.
    *out = (Tokens){.items = arena_take(arena, 2 * source.size + 1, sizeof *out->items)};
    Lexer lexer = {.grammar = grammar, .source = source, .line = 1, .out = out, .why = why};
    while (lexer.at < source.size) {
        const char *rest = source.at + lexer.at;
        const bool pair = source.size - lexer.at >= 2;
        if (*rest == '\n') {
            end_line(&lexer);
            lexer.line++;
            lexer.at++;
        } else if (*rest == ' ' || *rest == '\t' || (pair && memcmp(rest, "\r\n", 2) == 0)) {
            lexer.at++;
        } else if (pair && memcmp(rest, "//", 2) == 0) {
            const char *end = memchr(rest, '\n', source.size - lexer.at);
            lexer.at = end == nullptr ? source.size : (size_t)(end - source.at);
        } else if (pair && memcmp(rest, "/*", 2) == 0) {
            if (!skip_block_comment(&lexer)) {
                return false;
            }
        } else if (!take_token(&lexer)) {
            return false;
        }
    }
    end_line(&lexer);
    return true;
}

static void write_json_character(char c, FILE *out) {
    if (c == '"' || c == '\\') {
        (void)fprintf(out, "\\%c", c);
    } else if ((unsigned char)c < 0x20) {
        (void)fprintf(out, "\\u%04x", (unsigned)c);
    } else {
        (void)fputc(c, out);
    }
}

static void write_json(Span text, FILE *out) {
    (void)fputc('"', out);
    for (size_t i = 0; i < text.size; i++) {
        write_json_character(text.at[i], out);
    }
    (void)fputc('"', out);
}

static void write_words(const Words *words, FILE *out) {
    for (size_t i = 0; i < words->count; i++) {
        (void)fputs(i > 0 ? ", " : "", out);
        write_json(words->items[i], out);
    }
}

// Writes a rule as a regular expression inside a JSON string.
static void write_pattern(const Grammar *grammar, const Node *node, FILE *out) {
    if (node->kind == NODE_TEXT) {
        for (size_t i = 0; i < node->text.size; i++) {
            if (strchr("\\^$.|?*+()[]{}", node->text.at[i]) != nullptr) {
                (void)fputs("\\\\", out);
            }
            write_json_character(node->text.at[i], out);
        }
        return;
    }
    if (node->kind == NODE_NAME) {
        const char *pattern = class_pattern(node->text);
        if (pattern == nullptr) {
            write_pattern(grammar, find_rule(&grammar->token_rules, node->text)->body, out);
            return;
        }
        for (; *pattern != '\0'; pattern++) {
            write_json_character(*pattern, out);
        }
        return;
    }
    const bool grouped = node->kind != NODE_SEQUENCE;
    (void)fputs(grouped ? "(?:" : "", out);
    for (const Node *part = node->first; part != nullptr; part = part->next) {
        (void)fputs(node->kind == NODE_CHOICE && part != node->first ? "|" : "", out);
        write_pattern(grammar, part, out);
    }
    (void)fputs(grouped ? ")" : "", out);
    (void)fputs(node->kind == NODE_OPTION ? "?" : "", out);
    (void)fputs(node->kind == NODE_REPEAT ? "*" : "", out);
}

// What follows a declaration word in its rule.
static Span follower(const Grammar *grammar, Span word) {
    for (size_t i = 0; i < grammar->rules.count; i++) {
        const Node *option = grammar->rules.items[i].body->first;
        for (; option != nullptr; option = option->next) {
            const Node *part = option->first;
            if (part != nullptr && part->kind == NODE_TEXT && span_equal(part->text, word) && part->next != nullptr) {
                return part->next->text;
            }
        }
    }
    return (Span){};
}

void grammar_write_facts(const Grammar *grammar, FILE *out) {
    (void)fputs("{\"reserved\": [", out);
    write_words(&grammar->reserved, out);
    (void)fputs("],\n \"declarations\": [", out);
    for (size_t i = 0; i < grammar->contextual.count; i++) {
        (void)fputs(i > 0 ? ", {\"word\": " : "{\"word\": ", out);
        write_json(grammar->contextual.items[i], out);
        (void)fputs(", \"next\": ", out);
        write_json(follower(grammar, grammar->contextual.items[i]), out);
        (void)fputc('}', out);
    }
    (void)fputs("],\n \"patterns\": {", out);
    for (size_t i = 0; i < grammar->token_rules.count; i++) {
        (void)fputs(i > 0 ? ",\n  " : "\n  ", out);
        write_json(grammar->token_rules.items[i].name, out);
        (void)fputs(": \"", out);
        write_pattern(grammar, grammar->token_rules.items[i].body, out);
        (void)fputc('"', out);
    }
    (void)fputs("}}\n", out);
}

void grammar_write_tokens(Span source, Tokens tokens, FILE *out) {
    static const char *const NAMES[] = {
        [TOKEN_IDENT] = "Ident", [TOKEN_INT] = "IntLit", [TOKEN_FLOAT] = "FloatLit", [TOKEN_STRING] = "StringLit",
        [TOKEN_LINE_END] = "NL", [TOKEN_WORD] = "Word",  [TOKEN_MARK] = "Mark",
    };
    (void)fputc('[', out);
    for (size_t i = 0; i < tokens.count; i++) {
        const Token token = tokens.items[i];
        size_t column = 0;
        for (const char *at = token.text.at; at > source.at && at[-1] != '\n'; at--) {
            column += ((unsigned char)at[-1] & 0xC0U) != 0x80U;
        }
        (void)fprintf(out, "%s{\"kind\": \"%s\", \"line\": %zu, \"column\": %zu, \"text\": ", i > 0 ? ",\n " : "",
                      NAMES[token.kind], token.line, column);
        write_json(token.text, out);
        (void)fputc('}', out);
    }
    (void)fputs("]\n", out);
}
