// What the files of the grammar program share.
#ifndef MOA_GRAMMAR_INTERNAL_H
#define MOA_GRAMMAR_INTERNAL_H

#include "grammar.h"

#include <string.h>

typedef enum {
    NODE_TEXT,
    NODE_NAME,
    NODE_CHOICE,
    NODE_SEQUENCE,
    NODE_OPTION,
    NODE_REPEAT,
} NodeKind;

typedef struct Rule Rule;
typedef struct Node Node;

struct Node {
    NodeKind kind;
    Span text;        // NODE_TEXT and NODE_NAME
    const Rule *rule; // NODE_NAME that is no token and no character class
    TokenKind token;  // NODE_NAME without a rule
    Node *first;      // the others
    Node *next;
};

struct Rule {
    Span name;
    Node *body;
    size_t index;
};

enum { MAX_RULES = 128, MAX_WORDS = 64, MAX_MARKS = 64 };

typedef struct {
    Rule items[MAX_RULES];
    size_t count;
} Rules;

typedef struct {
    Span items[MAX_WORDS];
    size_t count;
} Words;

struct Grammar {
    Rules token_rules;
    Rules rules;
    Words reserved;
    Words contextual; // words that start a declaration and are names elsewhere
    Words marks;
};

static inline bool span_is(Span span, const char *text) {
    return span.size == strlen(text) && memcmp(span.at, text, span.size) == 0;
}

static inline bool span_equal(Span a, Span b) {
    return a.size == b.size && memcmp(a.at, b.at, a.size) == 0;
}

[[nodiscard]] bool words_hold(const Words *words, Span word);
[[nodiscard]] const Rule *find_rule(const Rules *rules, Span name);

// Fills a refusal and returns false, so a caller can return it at once.
[[gnu::format(printf, 3, 4)]] bool refuse(Refusal *why, size_t line, const char *format, ...);

// True when every name in a token rule is a token rule or a character class.
[[nodiscard]] bool token_names_known(const Rules *rules, const Node *node, Refusal *why);

// Adds the rules of an EBNF text. A `;` or the start of the next rule ends a rule.
[[nodiscard]] bool read_rules(Arena *arena, Span text, Rules *rules, Refusal *why);

#endif
