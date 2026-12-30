// The command line of the grammar program.
#include "internal.h"

static const char USAGE[] = "usage: moa_grammar check <page> <file>...\n"
                            "       moa_grammar tokens <page> <script>\n"
                            "       moa_grammar facts <page>\n"
                            "\n"
                            "check says if each script, and each moa block of a Markdown page, is in the grammar.\n"
                            "tokens writes the tokens of a script and facts the words and patterns, as JSON.\n";

static bool read_file(Arena *arena, const char *path, Span *out) {
    enum { MAX_BYTES = 1048576 };
    FILE *file = fopen(path, "rb");
    if (file == nullptr) {
        (void)fprintf(stderr, "moa_grammar: cannot open %s\n", path);
        return false;
    }
    char *text = arena_take(arena, MAX_BYTES, 1);
    const size_t size = fread(text, 1, MAX_BYTES, file);
    const bool whole = ferror(file) == 0 && size < MAX_BYTES;
    (void)fclose(file);
    if (!whole) {
        (void)fprintf(stderr, "moa_grammar: cannot read %s, or it has 1 MiB or more\n", path);
    }
    *out = (Span){text, size};
    return whole;
}

static bool check_text(const Grammar *grammar, const char *path, Span text, size_t lines_before) {
    Arena arena = {};
    Tokens tokens = {};
    Refusal why = {};
    const bool accepted =
        grammar_tokens(grammar, &arena, text, &tokens, &why) && grammar_accepts(grammar, &arena, tokens, &why);
    if (!accepted) {
        (void)fprintf(stderr, "%s:%zu: %s\n", path, lines_before + why.line, why.reason);
    }
    arena_free(&arena);
    return accepted;
}

// Checks each block between ```moa and ```. Adds the count of blocks.
static bool check_page(const Grammar *grammar, const char *path, Span page, size_t *blocks) {
    bool passed = true;
    size_t line = 0;
    size_t opened = 0;
    const char *block = nullptr;
    for (size_t at = 0; at < page.size;) {
        const char *start = page.at + at;
        const char *end = memchr(start, '\n', page.size - at);
        const size_t size = end == nullptr ? page.size - at : (size_t)(end - start);
        at += size + 1;
        line++;
        if (block != nullptr && span_is((Span){start, size}, "```")) {
            passed = check_text(grammar, path, (Span){block, (size_t)(start - block)}, opened) && passed;
            block = nullptr;
            *blocks += 1;
        } else if (block == nullptr && span_is((Span){start, size}, "```moa")) {
            block = start + size + 1;
            opened = line;
        }
    }
    if (block != nullptr) {
        (void)fprintf(stderr, "%s:%zu: the moa block has no end\n", path, opened);
    }
    return passed && block == nullptr;
}

static int check_files(const Grammar *grammar, Arena *arena, char **paths, int count) {
    bool passed = true;
    size_t checked = 0;
    for (int i = 0; i < count; i++) {
        Span text = {};
        const size_t length = strlen(paths[i]);
        if (!read_file(arena, paths[i], &text)) {
            passed = false;
        } else if (length > 3 && strcmp(paths[i] + length - 3, ".md") == 0) {
            passed = check_page(grammar, paths[i], text, &checked) && passed;
        } else {
            passed = check_text(grammar, paths[i], text, 0) && passed;
            checked++;
        }
    }
    (void)printf("moa_grammar: checked %zu texts\n", checked);
    return passed && checked > 0 ? 0 : 1;
}

static int write_tokens(const Grammar *grammar, Arena *arena, const char *path) {
    Span source = {};
    Tokens tokens = {};
    Refusal why = {};
    if (!read_file(arena, path, &source)) {
        return 1;
    }
    if (!grammar_tokens(grammar, arena, source, &tokens, &why)) {
        (void)fprintf(stderr, "%s:%zu: %s\n", path, why.line, why.reason);
        return 1;
    }
    grammar_write_tokens(source, tokens, stdout);
    return 0;
}

int main(int argc, char **argv) {
    const bool facts = argc == 3 && strcmp(argv[1], "facts") == 0;
    const bool tokens = argc == 4 && strcmp(argv[1], "tokens") == 0;
    const bool check = argc >= 4 && strcmp(argv[1], "check") == 0;
    if (!facts && !tokens && !check) {
        (void)fputs(USAGE, stderr);
        return 2;
    }
    Arena arena = {};
    Span page = {};
    Refusal why = {};
    int status = 1;
    const Grammar *grammar = read_file(&arena, argv[2], &page) ? grammar_load(&arena, page, &why) : nullptr;
    if (grammar == nullptr) {
        (void)fprintf(stderr, "moa_grammar: %s: %s\n", argv[2], why.reason);
    } else if (facts) {
        grammar_write_facts(grammar, stdout);
        status = 0;
    } else if (tokens) {
        status = write_tokens(grammar, &arena, argv[3]);
    } else {
        status = check_files(grammar, &arena, argv + 3, argc - 3);
    }
    arena_free(&arena);
    return status;
}
