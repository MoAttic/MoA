// The grammar of the page refuses known mistakes, and a damaged page is an error.
#include "internal.h"

#include <stdlib.h>

static int failures = 0;

static void expect(bool holds, const char *what, const char *detail) {
    if (!holds) {
        failures++;
        (void)fprintf(stderr, "grammar_test: %s: %s\n", what, detail);
    }
}

typedef struct {
    const char *source;
    size_t line;        // 0 when the source is valid
    const char *reason; // a part of the reason
} Case;

// A statement stands on line 2, inside `fn f() {`.
static const Case STATEMENTS[] = {
    {"let a = 1 +\n 2\nlet b = max(\n1,\n2)\nlet c = [1, 2,\n3]", 0, ""},
    {"let a = 1 /* one\ntwo */ let b = 2", 0, ""},
    {"let state = entity::at_goal(on)\nmigrate(state)", 0, ""},
    {"for i in 0..8 {\n}\nlet a = 0x1F + 0b10 + 1_000\nlet b = 1_0.5e-3", 0, ""},
    {"let a = 010", 2, "starts with 0"},
    {"let a = 1x", 2, "follows a number"},
    {"let a = 1.", 3, "'}'"},
    {"let a = \"open", 2, "0x22 starts no token"},
    {"let a = @", 2, "0x40 starts no token"},
    {"let \xC3\xA4 = 1", 2, "0xC3 starts no token"},
    {"/* open", 2, "no end"},
    {"let a = b < c < d", 2, "'<'"},
    {"if a {\n}\nelse {\n}", 4, "'else'"},
    {"let a = 1;", 2, "';'"},
    {"a++", 2, "'+'"},
    {"let a = b\n+ c", 3, "'+'"},
    {"let match = 1", 2, "'match'"},
};

static const Case FILES[] = {
    {"const A: i32 = 1\r\nconst B: i32 = 2", 0, ""},
    {"use engine::entity as e\n", 0, ""},
    {"var a: i32 = 1\n", 1, "'var'"},
    {"entity E {\nstate {\na: i32\n}\n}\n", 3, "line end"},
    {"const A: i32 = 1\nuse engine::entity\n", 2, "'use'"},
    {"fn f() {\n", 1, "too early"},
};

static void check_case(const Grammar *grammar, const Case *expected, const char *before, const char *after) {
    Arena arena = {};
    char source[256];
    (void)snprintf(source, sizeof source, "%s%s%s", before, expected->source, after);
    Tokens tokens = {};
    Refusal why = {};
    const bool accepted = grammar_tokens(grammar, &arena, (Span){source, strlen(source)}, &tokens, &why) &&
                          grammar_accepts(grammar, &arena, tokens, &why);
    expect(accepted == (expected->line == 0), expected->source, accepted ? "was accepted" : why.reason);
    if (!accepted) {
        expect(why.line == expected->line && strstr(why.reason, expected->reason) != nullptr, expected->source,
               why.reason);
    }
    arena_free(&arena);
}

// Changes one text of the page, which must then be refused with a reason.
static void check_damage(Span page, const char *old, const char *new, const char *reason) {
    Arena arena = {};
    char *copy = arena_take(&arena, page.size + 1, 1);
    memcpy(copy, page.at, page.size);
    char *place = strstr(copy, old);
    expect(place != nullptr && strlen(old) == strlen(new), "the page has no such text", old);
    if (place != nullptr) {
        memcpy(place, new, strlen(old));
        Refusal why = {};
        expect(grammar_load(&arena, (Span){copy, page.size}, &why) == nullptr, "a damaged page was loaded", old);
        expect(strstr(why.reason, reason) != nullptr, old, why.reason);
    }
    arena_free(&arena);
}

int main(int argc, char **argv) {
    FILE *file = argc == 2 ? fopen(argv[1], "rb") : nullptr;
    if (file == nullptr) {
        (void)fputs("usage: grammar_test <page>\n", stderr);
        return 2;
    }
    static char text[65536];
    const Span page = {text, fread(text, 1, sizeof text, file)};
    (void)fclose(file);
    Arena arena = {};
    Refusal why = {};
    const Grammar *grammar = grammar_load(&arena, page, &why);
    expect(grammar != nullptr, "the page", why.reason);
    if (grammar != nullptr) {
        for (size_t i = 0; i < sizeof STATEMENTS / sizeof *STATEMENTS; i++) {
            check_case(grammar, &STATEMENTS[i], "fn f() {\n", "\n}\n");
        }
        for (size_t i = 0; i < sizeof FILES / sizeof *FILES; i++) {
            check_case(grammar, &FILES[i], "", "");
        }
        check_damage(page, " while`.", " until`.", "'while'");
        check_damage(page, "Reserved words: `as ", "Reserved words: `az ", "'as'");
        check_damage(page, "Block       =", "Blocks      =", "undefined Block");
        check_damage(page, "Escape    =", "Escapes   =", "undefined Escape");
        check_damage(page, "IntLit    =", "IntLits   =", "token IntLit");
    }
    arena_free(&arena);
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
