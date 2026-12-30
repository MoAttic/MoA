// Loads the grammar page and runs its rules over tokens.
#include "internal.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>

static const struct {
    const char *name;
    TokenKind kind;
} TOKEN_NAMES[] = {
    {"Ident", TOKEN_IDENT},      {"IntLit", TOKEN_INT},  {"FloatLit", TOKEN_FLOAT},
    {"StringLit", TOKEN_STRING}, {"NL", TOKEN_LINE_END},
};

bool refuse(Refusal *why, size_t line, const char *format, ...) {
    va_list values;
    va_start(values, format);
    why->line = line;
    (void)vsnprintf(why->reason, sizeof why->reason, format, values);
    va_end(values);
    return false;
}

bool words_hold(const Words *words, Span word) {
    for (size_t i = 0; i < words->count; i++) {
        if (span_equal(words->items[i], word)) {
            return true;
        }
    }
    return false;
}

const Rule *find_rule(const Rules *rules, Span name) {
    for (size_t i = 0; i < rules->count; i++) {
        if (span_equal(rules->items[i].name, name)) {
            return &rules->items[i];
        }
    }
    return nullptr;
}

static bool add_word(Words *words, Span word) {
    if (words->count == MAX_WORDS) {
        return false;
    }
    words->items[words->count++] = word;
    return true;
}

// The next line of a text without its line end. False at the end of the text.
static bool next_line(Span *rest, Span *line) {
    if (rest->size == 0) {
        return false;
    }
    const char *end = memchr(rest->at, '\n', rest->size);
    line->at = rest->at;
    line->size = end == nullptr ? rest->size : (size_t)(end - rest->at);
    const size_t step = line->size + (end != nullptr);
    rest->at += step;
    rest->size -= step;
    return true;
}

static bool starts_with(Span span, const char *text) {
    return span.size >= strlen(text) && memcmp(span.at, text, strlen(text)) == 0;
}

// Takes every word between back quotes.
static bool read_words(Span line, Words *words) {
    bool quoted = false;
    for (size_t at = 0; at < line.size;) {
        size_t size = 0;
        while (at + size < line.size && isalpha((unsigned char)line.at[at + size]) != 0) {
            size++;
        }
        if (size > 0 && quoted && !add_word(words, (Span){line.at + at, size})) {
            return false;
        }
        if (size == 0 && line.at[at] == '`') {
            quoted = !quoted;
        }
        at += size > 0 ? size : 1;
    }
    return words->count > 0;
}

static bool read_page(Arena *arena, Span page, Grammar *grammar, Refusal *why) {
    Rules *into = nullptr;
    const char *block = nullptr;
    Span line = {};
    while (next_line(&page, &line)) {
        if (block != nullptr && starts_with(line, "```")) {
            const Span text = {block, (size_t)(line.at - block)};
            block = nullptr;
            if (into != nullptr && !read_rules(arena, text, into, why)) {
                return false;
            }
        } else if (block == nullptr && starts_with(line, "```")) {
            block = page.at;
            into = span_is(line, "```ebnf") ? &grammar->rules : nullptr;
            into = span_is(line, "```text") ? &grammar->token_rules : into;
        } else if (block == nullptr && starts_with(line, "Reserved words: ")) {
            if (!read_words(line, &grammar->reserved)) {
                return refuse(why, 0, "the page has no usable list of reserved words");
            }
        } else if (block == nullptr && starts_with(line, "The words `")) {
            // The sentence goes on with an example, which is no part of the list.
            for (size_t at = 0; at < line.size; at++) {
                if (starts_with((Span){line.at + at, line.size - at}, " start a declaration")) {
                    line.size = at;
                }
            }
            if (!read_words(line, &grammar->contextual)) {
                return refuse(why, 0, "the page has no usable list of declaration words");
            }
        }
    }
    return true;
}

// Links each name to its rule or token and collects the marks and words of the rules.
static bool resolve(Grammar *grammar, Node *node, Words *seen, Refusal *why) {
    for (; node != nullptr; node = node->next) {
        if (node->kind == NODE_TEXT) {
            Words *into = isalpha((unsigned char)*node->text.at) != 0 ? seen : &grammar->marks;
            if (!words_hold(into, node->text) && !add_word(into, node->text)) {
                return refuse(why, 0, "the page has too many words");
            }
        } else if (node->kind == NODE_NAME) {
            node->rule = find_rule(&grammar->rules, node->text);
            bool known = node->rule != nullptr;
            for (size_t i = 0; !known && i < sizeof TOKEN_NAMES / sizeof *TOKEN_NAMES; i++) {
                known = span_is(node->text, TOKEN_NAMES[i].name);
                node->token = TOKEN_NAMES[i].kind;
            }
            if (!known) {
                return refuse(why, 0, "a rule uses the undefined %.*s", (int)node->text.size, node->text.at);
            }
        } else if (!resolve(grammar, node->first, seen, why)) {
            return false;
        }
    }
    return true;
}

const Grammar *grammar_load(Arena *arena, Span page, Refusal *why) {
    Grammar *grammar = arena_take(arena, 1, sizeof *grammar);
    if (!read_page(arena, page, grammar, why)) {
        return nullptr;
    }
    Words seen = {};
    for (size_t i = 0; i < grammar->rules.count; i++) {
        if (!resolve(grammar, grammar->rules.items[i].body, &seen, why)) {
            return nullptr;
        }
    }
    for (size_t i = 0; i < seen.count; i++) {
        const Span word = seen.items[i];
        if (!words_hold(&grammar->reserved, word) && !words_hold(&grammar->contextual, word)) {
            (void)refuse(why, 0, "no word list of the page has '%.*s'", (int)word.size, word.at);
            return nullptr;
        }
    }
    if (seen.count != grammar->reserved.count + grammar->contextual.count) {
        (void)refuse(why, 0, "a word list of the page has a word that no rule uses");
        return nullptr;
    }
    for (size_t i = 0; i < grammar->token_rules.count; i++) {
        if (!token_names_known(&grammar->token_rules, grammar->token_rules.items[i].body, why)) {
            return nullptr;
        }
    }
    static const char *const NEEDED[] = {"Ident", "IntLit", "FloatLit", "StringLit"};
    for (size_t i = 0; i < sizeof NEEDED / sizeof *NEEDED; i++) {
        if (find_rule(&grammar->token_rules, (Span){NEEDED[i], strlen(NEEDED[i])}) == nullptr) {
            (void)refuse(why, 0, "the page does not define the token %s", NEEDED[i]);
            return nullptr;
        }
    }
    return grammar;
}

// The places where a rule can end. A block of a script can hold as many statements.
enum { MAX_ENDS = 256 };

typedef struct {
    size_t count;
    uint32_t at[MAX_ENDS];
} Ends;

typedef struct {
    const Grammar *grammar;
    Arena *arena;
    Tokens tokens;
    Ends **known; // by rule and place
    size_t furthest;
    bool overflowed;
} Run;

static void add_end(Run *run, Ends *ends, uint32_t place) {
    for (size_t i = 0; i < ends->count; i++) {
        if (ends->at[i] == place) {
            return;
        }
    }
    if (ends->count == MAX_ENDS) {
        run->overflowed = true;
        return;
    }
    ends->at[ends->count++] = place;
}

static bool leaf_fits(const Run *run, const Node *node, Token token) {
    if (node->kind == NODE_NAME) {
        return token.kind == node->token;
    }
    const bool literal = token.kind == TOKEN_WORD || token.kind == TOKEN_MARK ||
                         (token.kind == TOKEN_IDENT && words_hold(&run->grammar->contextual, token.text));
    return literal && span_equal(token.text, node->text);
}

static void add_node_ends(Run *run, const Node *node, uint32_t place, Ends *ends);

static void add_rule_ends(Run *run, const Rule *rule, uint32_t place, Ends *ends) {
    Ends **known = &run->known[rule->index * (run->tokens.count + 1) + place];
    if (*known == nullptr) {
        Ends found;
        found.count = 0;
        add_node_ends(run, rule->body, place, &found);
        const size_t size = offsetof(Ends, at) + found.count * sizeof *found.at;
        *known = arena_take(run->arena, 1, size);
        memcpy(*known, &found, size);
    }
    for (size_t i = 0; i < (*known)->count; i++) {
        add_end(run, ends, (*known)->at[i]);
    }
}

static void add_sequence_ends(Run *run, const Node *part, uint32_t place, Ends *ends) {
    if (part == nullptr) {
        add_end(run, ends, place);
        return;
    }
    Ends places;
    places.count = 0;
    add_node_ends(run, part, place, &places);
    for (size_t i = 0; i < places.count; i++) {
        add_sequence_ends(run, part->next, places.at[i], ends);
    }
}

static void add_repeat_ends(Run *run, const Node *inner, uint32_t place, Ends *ends) {
    Ends places;
    places.count = 0;
    add_end(run, &places, place);
    for (size_t i = 0; i < places.count; i++) {
        add_node_ends(run, inner, places.at[i], &places);
        add_end(run, ends, places.at[i]);
    }
}

static void add_node_ends(Run *run, const Node *node, uint32_t place, Ends *ends) {
    switch (node->kind) {
    case NODE_NAME:
        if (node->rule != nullptr) {
            add_rule_ends(run, node->rule, place, ends);
            return;
        }
        [[fallthrough]];
    case NODE_TEXT:
        run->furthest = place > run->furthest ? place : run->furthest;
        if (place < run->tokens.count && leaf_fits(run, node, run->tokens.items[place])) {
            add_end(run, ends, place + 1);
        }
        return;
    case NODE_CHOICE:
        for (const Node *option = node->first; option != nullptr; option = option->next) {
            add_node_ends(run, option, place, ends);
        }
        return;
    case NODE_SEQUENCE:
        add_sequence_ends(run, node->first, place, ends);
        return;
    case NODE_OPTION:
        add_end(run, ends, place);
        add_node_ends(run, node->first, place, ends);
        return;
    case NODE_REPEAT:
        add_repeat_ends(run, node->first, place, ends);
        return;
    }
}

bool grammar_accepts(const Grammar *grammar, Arena *arena, Tokens tokens, Refusal *why) {
    static const char START[] = "File";
    const Rule *file = find_rule(&grammar->rules, (Span){START, sizeof START - 1});
    if (file == nullptr || tokens.count >= UINT32_MAX) {
        return refuse(why, 0, "the page has no rule File, or the script is too long");
    }
    Run run = {.grammar = grammar, .arena = arena, .tokens = tokens};
    run.known = (Ends **)arena_take(arena, grammar->rules.count * (tokens.count + 1), sizeof *run.known);
    Ends ends;
    ends.count = 0;
    add_rule_ends(&run, file, 0, &ends);
    for (size_t i = 0; i < ends.count; i++) {
        if (ends.at[i] == tokens.count) {
            return true;
        }
    }
    if (run.overflowed) {
        return refuse(why, 0, "one block has more than %d parts, which is the bound of this program", MAX_ENDS);
    }
    if (run.furthest == tokens.count) {
        return refuse(why, tokens.count == 0 ? 0 : tokens.items[tokens.count - 1].line, "the file ends too early");
    }
    const Token odd = tokens.items[run.furthest];
    if (odd.kind == TOKEN_LINE_END) {
        return refuse(why, odd.line, "the grammar does not allow a line end here");
    }
    const int size = odd.text.size > 80 ? 80 : (int)odd.text.size;
    return refuse(why, odd.line, "the grammar does not allow '%.*s' here", size, odd.text.at);
}
