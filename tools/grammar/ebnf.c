// Reads EBNF text into rules.
#include "internal.h"

#include <ctype.h>

typedef enum { MARK_END, MARK_TEXT, MARK_NAME, MARK_SIGN } MarkKind;

typedef struct {
    MarkKind kind;
    Span text;
} Mark;

typedef struct {
    Arena *arena;
    Span text;
    size_t at;
    Refusal *why;
    bool failed;
} Reader;

static bool is_name_character(char c) {
    return isalnum((unsigned char)c) != 0 || c == '_';
}

static void skip_blanks(Reader *reader) {
    const Span text = reader->text;
    while (reader->at < text.size) {
        const char *rest = text.at + reader->at;
        if (isspace((unsigned char)*rest) != 0) {
            reader->at++;
        } else if (text.size - reader->at >= 2 && memcmp(rest, "(*", 2) == 0) {
            while (reader->at < text.size && !(text.at[reader->at] == ')' && text.at[reader->at - 1] == '*')) {
                reader->at++;
            }
            reader->at += reader->at < text.size;
        } else {
            return;
        }
    }
}

static Mark next_mark(Reader *reader) {
    skip_blanks(reader);
    if (reader->at == reader->text.size) {
        return (Mark){.kind = MARK_END};
    }
    const char *start = reader->text.at + reader->at;
    const size_t left = reader->text.size - reader->at;
    size_t size = 1;
    if (*start == '"' || *start == '\'') {
        const char *end = memchr(start + 1, *start, left - 1);
        if (end == nullptr || end == start + 1) {
            reader->failed = true;
            (void)refuse(reader->why, 0, "an EBNF text is empty or has no end");
            return (Mark){.kind = MARK_END};
        }
        size = (size_t)(end - start) + 1;
        reader->at += size;
        return (Mark){.kind = MARK_TEXT, .text = {start + 1, size - 2}};
    }
    if (is_name_character(*start)) {
        while (size < left && is_name_character(start[size])) {
            size++;
        }
        reader->at += size;
        return (Mark){.kind = MARK_NAME, .text = {start, size}};
    }
    reader->at++;
    return (Mark){.kind = MARK_SIGN, .text = {start, 1}};
}

static Mark peek_mark(Reader *reader) {
    const size_t at = reader->at;
    const Mark mark = next_mark(reader);
    reader->at = at;
    return mark;
}

static bool is_sign(Mark mark, char sign) {
    return mark.kind == MARK_SIGN && *mark.text.at == sign;
}

static bool starts_rule(Reader *reader) {
    const size_t at = reader->at;
    const bool starts = next_mark(reader).kind == MARK_NAME && is_sign(next_mark(reader), '=');
    reader->at = at;
    return starts;
}

static Node *new_node(Reader *reader, NodeKind kind, Span text) {
    Node *node = arena_take(reader->arena, 1, sizeof *node);
    node->kind = kind;
    node->text = text;
    return node;
}

static Node *read_choice(Reader *reader);

// Reads one part of a sequence. Null when the sequence ends here.
static Node *read_part(Reader *reader) {
    const size_t start = reader->at;
    if (starts_rule(reader)) {
        return nullptr;
    }
    const Mark mark = next_mark(reader);
    if (mark.kind == MARK_TEXT || mark.kind == MARK_NAME) {
        return new_node(reader, mark.kind == MARK_TEXT ? NODE_TEXT : NODE_NAME, mark.text);
    }
    char end = 0;
    if (is_sign(mark, '(')) {
        end = ')';
    } else if (is_sign(mark, '[')) {
        end = ']';
    } else if (is_sign(mark, '{')) {
        end = '}';
    } else {
        reader->at = start;
        return nullptr;
    }
    Node *inner = read_choice(reader);
    if (!is_sign(next_mark(reader), end)) {
        reader->failed = true;
        (void)refuse(reader->why, 0, "an EBNF %c has no end", *mark.text.at);
    }
    if (end == ')') {
        return inner;
    }
    Node *node = new_node(reader, end == ']' ? NODE_OPTION : NODE_REPEAT, mark.text);
    node->first = inner;
    return node;
}

static Node *read_choice(Reader *reader) {
    Node *choice = new_node(reader, NODE_CHOICE, (Span){});
    Node **option = &choice->first;
    do {
        *option = new_node(reader, NODE_SEQUENCE, (Span){});
        Node **part = &(*option)->first;
        while (!reader->failed && (*part = read_part(reader)) != nullptr) {
            part = &(*part)->next;
        }
        option = &(*option)->next;
    } while (!reader->failed && is_sign(peek_mark(reader), '|') && next_mark(reader).kind == MARK_SIGN);
    return choice;
}

bool read_rules(Arena *arena, Span text, Rules *rules, Refusal *why) {
    Reader reader = {.arena = arena, .text = text, .why = why};
    while (peek_mark(&reader).kind != MARK_END) {
        if (!starts_rule(&reader)) {
            const Mark odd = next_mark(&reader);
            return refuse(why, 0, "expected an EBNF rule at '%.*s'", (int)odd.text.size, odd.text.at);
        }
        const Span name = next_mark(&reader).text;
        (void)next_mark(&reader);
        if (find_rule(rules, name) != nullptr || rules->count == MAX_RULES) {
            return refuse(why, 0, "the page defines %.*s twice or has too many rules", (int)name.size, name.at);
        }
        Rule *rule = &rules->items[rules->count];
        *rule = (Rule){.name = name, .body = read_choice(&reader), .index = rules->count};
        rules->count++;
        if (is_sign(peek_mark(&reader), ';')) {
            (void)next_mark(&reader);
        }
        if (reader.failed) {
            return false;
        }
    }
    return !reader.failed;
}
