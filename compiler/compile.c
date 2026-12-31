// The steps from a source to a module, and the package manifest.
#include "emit.h"

#include "json.h"

enum { BAD_FILE = 4005, NO_HOST_NAME = 4001, NO_HOST_VERSION = 4003 };

// Finds a module of the table without its version.
static bool offers(const HostTable *table, Text name) {
    for (uint32_t i = 0; i < table->module_count; i++) {
        if (text_equal(table->modules[i].name, name)) {
            return true;
        }
    }
    return false;
}

static bool read_request(const HostTable *table, const Json *entry, Package *out, const HostModule **slot,
                         Problem *why) {
    if (entry->kind != JSON_STRING) {
        return problem_set(why, BAD_FILE, "a request of moa.json is no string");
    }
    const Text name = entry->text;
    *slot = table_module(table, name);
    if (*slot == nullptr) {
        size_t size = name.size;
        while (size > 0 && name.at[size - 1] != '@') {
            size--;
        }
        const bool other = size > 0 && offers(table, (Text){name.at, size - 1});
        return problem_set(why, other ? NO_HOST_VERSION : NO_HOST_NAME, "the host does not offer %.*s", (int)name.size,
                           name.at);
    }
    for (size_t i = 0; i < out->request_count; i++) {
        if (text_equal(out->requests[i]->name, (*slot)->name)) {
            return problem_set(why, BAD_FILE, "moa.json requests %.*s twice", (int)(*slot)->name.size,
                               (*slot)->name.at);
        }
    }
    out->request_count++;
    return true;
}

bool package_read(Arena *arena, Text manifest, const HostTable *table, Package *out, Problem *why) {
    static const char *const KEYS[] = {"schema", "name", "version", "requests", "release", nullptr};
    *out = (Package){.table = table};
    const Json *root = json_read(arena, manifest, why);
    if (root == nullptr || !json_has_keys(root, "moa.json", KEYS, why)) {
        return false;
    }
    const Json *schema = json_get(root, "schema");
    const Json *name = json_get(root, "name");
    const Json *version = json_get(root, "version");
    const Json *requests = json_get(root, "requests");
    if (schema->kind != JSON_STRING || !text_is(schema->text, "moa.package/1") || name->kind != JSON_STRING ||
        version->kind != JSON_STRING || requests->kind != JSON_ARRAY ||
        json_get(root, "release")->kind != JSON_OBJECT) {
        return problem_set(why, BAD_FILE, "moa.json is not of the schema moa.package/1");
    }
    out->name = name->text;
    out->version = version->text;
    const HostModule **list = (const HostModule **)arena_take(arena, requests->count, sizeof *list);
    out->requests = list;
    for (const Json *entry = requests->first; entry != nullptr; entry = entry->next) {
        if (!read_request(table, entry, out, &list[out->request_count], why)) {
            return false;
        }
    }
    return true;
}

static bool read_program(Program *program, Text source, Diagnostics *out) {
    program->report = (Report){.arena = program->arena, .source = source, .out = out};
    Token *tokens = nullptr;
    size_t count = 0;
    return lex(&program->report, &tokens, &count) && parse(&program->report, tokens, count, &program->file) &&
           check(program);
}

bool moa_check(Arena *arena, Text source, const Package *package, Diagnostics *out) {
    Program program = {.arena = arena, .package = package};
    return read_program(&program, source, out);
}

bool moa_compile(Arena *arena, Text source, const Package *package, Diagnostics *out, Text *wasm) {
    Program program = {.arena = arena, .package = package};
    if (!read_program(&program, source, out)) {
        return false;
    }
    Output output = {.program = &program, .arena = arena, .data = {.arena = arena}};
    emit_functions(&output);
    if (!write_module(&output, wasm)) {
        return false;
    }
    // A refusal here is a fault of the compiler or a file past the bounds of the verifier.
    Module module = {};
    Problem why = {};
    if (!module_read(arena, *wasm, package->table, &module, &why)) {
        return report(&program.report, why.code, (Range){0, 0, 1}, "the verifier refused the module: %s", why.text);
    }
    return true;
}
