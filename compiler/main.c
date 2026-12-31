// The moa command.
#include "compiler.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const char USAGE[] =
    "usage: moa check <file.moa> [--json]\n"
    "       moa build <package> --out <folder> [--json]\n"
    "\n"
    "check says what is wrong with one file. build writes one .wasm for each .moa file of a package.\n"
    "Both read moa.json and moa.capabilities.json beside the sources. --json gives one diagnostic for\n"
    "each line. The exit status is 0 without an error, 1 with a diagnostic and 2 for a wrong command\n"
    "line or a file that cannot be read.\n";

enum { STATUS_GOOD = 0, STATUS_DIAGNOSTIC = 1, STATUS_UNREADABLE = 2, MAX_BYTES = 16777216 };

static bool read_file(Arena *arena, const char *path, Text *out) {
    FILE *file = fopen(path, "rb");
    if (file == nullptr) {
        (void)fprintf(stderr, "moa: cannot open %s\n", path);
        return false;
    }
    Bytes bytes = {.arena = arena};
    char part[16384];
    // A short read is the end of the file or an error.
    size_t size = sizeof part;
    while (bytes.size < MAX_BYTES && size == sizeof part) {
        size = fread(part, 1, sizeof part, file);
        bytes_add(&bytes, part, size);
    }
    const bool whole = ferror(file) == 0 && bytes.size < MAX_BYTES;
    (void)fclose(file);
    if (!whole) {
        (void)fprintf(stderr, "moa: cannot read %s, or it has 16 MiB or more\n", path);
    }
    *out = (Text){(const char *)bytes.at, bytes.size};
    return whole;
}

static bool write_file(const char *path, Text bytes) {
    FILE *file = fopen(path, "wb");
    bool whole = file != nullptr && fwrite(bytes.at, 1, bytes.size, file) == bytes.size;
    if (file != nullptr) {
        whole = fclose(file) == 0 && whole;
    }
    if (!whole) {
        (void)fprintf(stderr, "moa: cannot write %s\n", path);
    }
    return whole;
}

static void print_json(const char *text) {
    (void)putchar('"');
    for (const char *at = text; *at != '\0'; at++) {
        if (*at == '"' || *at == '\\') {
            (void)printf("\\%c", *at);
        } else if ((unsigned char)*at < 0x20) {
            (void)printf("\\u%04x", (unsigned)*at);
        } else {
            (void)putchar(*at);
        }
    }
    (void)putchar('"');
}

static void print_diagnostic(const char *path, const Diagnostic *found, bool json) {
    if (!json) {
        (void)fprintf(stderr, "%s:%u:%u: MOA%d: %s\n", path, found->line, found->column, found->code, found->text.at);
        return;
    }
    (void)fputs("{\"file\": ", stdout);
    print_json(path);
    (void)printf(
        ", \"code\": \"MOA%d\", \"line\": %u, \"column\": %u, \"end_line\": %u, \"end_column\": %u, \"text\": ",
        found->code, found->line, found->column, found->end_line, found->end_column);
    print_json(found->text.at);
    (void)fputs("}\n", stdout);
}

static int print_problem(const char *path, const Problem *why, bool json) {
    const Diagnostic found = {
        .code = why->code, .line = 1, .column = 1, .end_line = 1, .end_column = 1, .text = text_of(why->text)};
    print_diagnostic(path, &found, json);
    return STATUS_DIAGNOSTIC;
}

static int read_package(Arena *arena, const char *folder, HostTable *table, Package *package, bool json) {
    Problem why = {};
    Text text = {};
    const char *path = text_format(arena, "%s/moa.capabilities.json", folder).at;
    if (!read_file(arena, path, &text)) {
        return STATUS_UNREADABLE;
    }
    if (!table_read(arena, text, table, &why)) {
        return print_problem(path, &why, json);
    }
    path = text_format(arena, "%s/moa.json", folder).at;
    if (!read_file(arena, path, &text)) {
        return STATUS_UNREADABLE;
    }
    return package_read(arena, text, table, package, &why) ? STATUS_GOOD : print_problem(path, &why, json);
}

// Checks one file, and writes its module when there is a place for it.
static int compile_file(const Package *package, const char *path, const char *target, bool json) {
    Arena arena = {};
    Text source = {};
    Text wasm = {};
    Diagnostics found = {};
    int status = STATUS_UNREADABLE;
    if (read_file(&arena, path, &source)) {
        const bool good = moa_compile(&arena, source, package, &found, &wasm);
        for (size_t i = 0; i < found.count; i++) {
            print_diagnostic(path, &found.items[i], json);
        }
        status = good ? STATUS_GOOD : STATUS_DIAGNOSTIC;
        if (good && target != nullptr && !write_file(target, wasm)) {
            status = STATUS_UNREADABLE;
        }
    }
    arena_free(&arena);
    return status;
}

static int check_file(Arena *arena, const char *path, bool json) {
    HostTable table = {};
    Package package = {};
    const char *slash = strrchr(path, '/');
    const Text folder = slash == nullptr ? text_of(".") : text_copy(arena, (Text){path, (size_t)(slash - path) + 1});
    const int status = read_package(arena, folder.at, &table, &package, json);
    return status != STATUS_GOOD ? status : compile_file(&package, path, nullptr, json);
}

static int compare_names(const void *a, const void *b) {
    const char *const *left = (const char *const *)a;
    const char *const *right = (const char *const *)b;
    return strcmp(*left, *right);
}

// Lists the .moa files of a folder in the order of their names, so every machine builds alike.
static bool list_sources(Arena *arena, const char *folder, const char ***out, size_t *count) {
    DIR *entries = opendir(folder);
    if (entries == nullptr) {
        (void)fprintf(stderr, "moa: cannot open %s\n", folder);
        return false;
    }
    size_t room = 0;
    const char **names = nullptr;
    // One thread runs, and the name is copied before the next read.
    // NOLINTNEXTLINE(concurrency-mt-unsafe)
    for (const struct dirent *entry = readdir(entries); entry != nullptr; entry = readdir(entries)) {
        const Text name = text_of(entry->d_name);
        if (name.size <= 4 || strcmp(name.at + name.size - 4, ".moa") != 0) {
            continue;
        }
        if (*count == room) {
            room = 2 * room + 16;
            const char **grown = (const char **)arena_take(arena, room, sizeof *grown);
            for (size_t i = 0; i < *count; i++) {
                grown[i] = names[i];
            }
            names = grown;
        }
        names[(*count)++] = text_copy(arena, (Text){name.at, name.size - 4}).at;
    }
    (void)closedir(entries);
    if (*count == 0) {
        (void)fprintf(stderr, "moa: %s holds no .moa file\n", folder);
        return false;
    }
    qsort((void *)names, *count, sizeof *names, compare_names);
    *out = names;
    return true;
}

static int build_package(Arena *arena, const char *folder, const char *target, bool json) {
    HostTable table = {};
    Package package = {};
    int status = read_package(arena, folder, &table, &package, json);
    const char **names = nullptr;
    size_t count = 0;
    if (status != STATUS_GOOD) {
        return status;
    }
    if (!list_sources(arena, folder, &names, &count)) {
        return STATUS_UNREADABLE;
    }
    if (mkdir(target, 0777) != 0 && errno != EEXIST) {
        (void)fprintf(stderr, "moa: cannot make %s\n", target);
        return STATUS_UNREADABLE;
    }
    for (size_t i = 0; i < count; i++) {
        const Text source = text_format(arena, "%s/%s.moa", folder, names[i]);
        const Text module = text_format(arena, "%s/%s.wasm", target, names[i]);
        const int result = compile_file(&package, source.at, module.at, json);
        status = result > status ? result : status;
    }
    return status;
}

int main(int argc, char **argv) {
    int count = 0;
    bool json = false;
    // --json counts at the end alone, so a file may have this name.
    for (; count < argc && !json; count++) {
        json = count > 0 && count == argc - 1 && strcmp(argv[count], "--json") == 0;
    }
    count -= json;
    const bool checks = count == 3 && strcmp(argv[1], "check") == 0;
    const bool builds = count == 5 && strcmp(argv[1], "build") == 0 && strcmp(argv[3], "--out") == 0;
    if (!checks && !builds) {
        (void)fputs(USAGE, stderr);
        return STATUS_UNREADABLE;
    }
    Arena arena = {};
    const int status = checks ? check_file(&arena, argv[2], json) : build_package(&arena, argv[2], argv[4], json);
    arena_free(&arena);
    return status;
}
