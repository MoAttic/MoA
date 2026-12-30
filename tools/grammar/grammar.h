// Runs the grammar that docs/specification/MoaGrammar.md defines.
//
// This proves that the page and the scripts agree. It is no MoA frontend: it says if a text is in
// the grammar, builds no tree and knows no types. Tokens, reserved words and rules come from the
// page.
#ifndef MOA_GRAMMAR_GRAMMAR_H
#define MOA_GRAMMAR_GRAMMAR_H

#include "arena.h"

#include <stddef.h>
#include <stdio.h>

typedef struct {
    const char *at;
    size_t size;
} Span;

typedef enum {
    TOKEN_IDENT,
    TOKEN_INT,
    TOKEN_FLOAT,
    TOKEN_STRING,
    TOKEN_LINE_END,
    TOKEN_WORD,
    TOKEN_MARK,
} TokenKind;

typedef struct {
    TokenKind kind;
    Span text;
    size_t line;
} Token;

typedef struct {
    Token *items;
    size_t count;
} Tokens;

typedef struct Grammar Grammar;

// Why a page or a script was refused. The line counts from 1, and 0 stands for no line.
typedef struct {
    size_t line;
    char reason[160];
} Refusal;

// Reads the page. Returns null when it is not consistent. The page must outlive the grammar.
[[nodiscard]] const Grammar *grammar_load(Arena *arena, Span page, Refusal *why);

// Splits a source into tokens. False when a character starts no token.
[[nodiscard]] bool grammar_tokens(const Grammar *grammar, Arena *arena, Span source, Tokens *out, Refusal *why);

// True when the tokens form a whole file.
[[nodiscard]] bool grammar_accepts(const Grammar *grammar, Arena *arena, Tokens tokens, Refusal *why);

// Writes the words and the token patterns as JSON, for the color rules of an editor.
void grammar_write_facts(const Grammar *grammar, FILE *out);

// Writes tokens as a JSON array. A column counts characters from 0.
void grammar_write_tokens(Span source, Tokens tokens, FILE *out);

#endif
