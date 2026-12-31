// Compiles every script of a package and runs its case. After each event of a Run case the state,
// the commands and the fuel must agree with it, with every bit of a float. A Reload case swaps
// name.moa for name.next.moa, and each entity must have the listed state or its old one.
//
//   case_test <package>...
#include "compiler.h"
#include "json.h"
#include "module.h"

#include "../runtime/values.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SELF = 1, MAX_ARGS = 16 };

typedef struct {
    Arena *arena;
    const char *name;
    const Json *root;
    const Json *command; // the next one the case expects
    size_t event;
    int failures;
} Case;

// What one function of the host answers with or is held against.
typedef struct {
    Case *owner;
    const HostFunction *function;
    Text name; // engine::sound::play
} Bound;

static void fail(Case *owner, const char *what, Text detail) {
    owner->failures++;
    (void)fprintf(stderr, "case_test: %s, event %zu: %s %.*s\n", owner->name, owner->event, what, (int)detail.size,
                  detail.at);
}

static Text read_text_file(Arena *arena, const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == nullptr) {
        (void)fprintf(stderr, "case_test: cannot open %s\n", path);
        exit(EXIT_FAILURE);
    }
    Bytes bytes = {.arena = arena};
    char part[4096];
    size_t size = sizeof part;
    while (size == sizeof part) {
        size = fread(part, 1, sizeof part, file);
        bytes_add(&bytes, part, size);
    }
    (void)fclose(file);
    return (Text){(const char *)bytes.at, bytes.size};
}

// Writes a JSON value in the layout of a type. False when it has another form.
static bool put_json(const Type *type, const Json *value, uint8_t *to) {
    if (value == nullptr) {
        return false;
    }
    if (type->kind == TYPE_STRUCT) {
        bool valid = value->kind == JSON_OBJECT && value->count == type->count;
        for (uint32_t i = 0; valid && i < type->count; i++) {
            Arena arena = {};
            const char *name = text_copy(&arena, type->fields[i].name).at;
            valid = put_json(type->fields[i].type, json_get(value, name), to + type->fields[i].offset);
            arena_free(&arena);
        }
        return valid;
    }
    if (type->kind == TYPE_ARRAY) {
        bool valid = value->kind == JSON_ARRAY && value->count == type->count;
        for (const Json *part = value->first; valid && part != nullptr; part = part->next) {
            valid = put_json(type->element, part, to);
            to += type->element->size;
        }
        return valid;
    }
    if (type->kind == TYPE_BOOL) {
        *to = value->truth;
        return value->kind == JSON_BOOL;
    }
    if (type->kind == TYPE_F32) {
        const float number = strtof(value->text.at != nullptr ? value->text.at : "", nullptr);
        memcpy(to, &number, sizeof number);
        return value->kind == JSON_FLOAT || value->kind == JSON_INTEGER;
    }
    if (type->kind == TYPE_F64) {
        memcpy(to, &value->number, sizeof value->number);
        return value->kind == JSON_FLOAT || value->kind == JSON_INTEGER;
    }
    memcpy(to, &value->integer, type->size);
    return value->kind == JSON_INTEGER;
}

static MoaValue value_of(Case *owner, const Type *type, const Json *json) {
    uint8_t *bytes = arena_take(owner->arena, type->size, 1);
    if (!put_json(type, json, bytes)) {
        fail(owner, "a value of the case has a wrong form", text_of(""));
    }
    return value_from_bytes(type, bytes);
}

static bool answer(void *user, const MoaValue *args, size_t count, MoaValue *result, void *result_bytes) {
    const Bound *bound = user;
    const Json *queries = json_get(bound->owner->root, "queries");
    const char *name = text_copy(bound->owner->arena, bound->name).at;
    (void)args;
    (void)count;
    const Json *found = json_get(queries, name);
    if (found == nullptr) {
        fail(bound->owner, "the case has no answer for", bound->name);
        return false;
    }
    const Type *type = bound->function->result;
    const MoaValue value = value_of(bound->owner, type, found);
    if (result_bytes != nullptr) {
        memcpy(result_bytes, value.bytes, type->size);
    } else {
        *result = value;
    }
    return true;
}

static bool same_argument(Case *owner, const Type *type, const MoaValue *found, const Json *wanted) {
    if (type->kind == TYPE_STR) {
        return wanted->kind == JSON_STRING && text_equal(wanted->text, (Text){found->bytes, found->size});
    }
    const MoaValue value = value_of(owner, type, wanted);
    if (type_is_compound(type)) {
        return memcmp(value.bytes, found->bytes, type->size) == 0;
    }
    return value_to_slot(type, &value) == value_to_slot(type, found);
}

static void take_command(void *user, const MoaValue *args, size_t count) {
    const Bound *bound = user;
    Case *owner = bound->owner;
    const Json *wanted = owner->command;
    if (wanted == nullptr) {
        fail(owner, "the case does not expect the command", bound->name);
        return;
    }
    owner->command = wanted->next;
    const Json *part = wanted->first;
    if (!text_equal(part->text, bound->name) || wanted->count != count + 1) {
        fail(owner, "the case expects another command than", bound->name);
        return;
    }
    for (size_t i = 0; i < count; i++) {
        part = part->next;
        if (!same_argument(owner, bound->function->params[i].type, &args[i], part)) {
            fail(owner, "another argument reached", bound->name);
        }
    }
}

static bool alive(void *user, MoaEntity entity) {
    (void)user;
    return entity != 0;
}

static void report_fault(void *user, const MoaFault *fault) {
    Case *owner = user;
    (void)fprintf(stderr, "case_test: %s: fault %d on line %u\n", owner->name, fault->code, fault->line);
    owner->failures++;
}

static MoaRuntime *new_host(Case *owner, Text table_text, const HostTable *table) {
    const MoaHost host = {.user = owner,
                          .alive = alive,
                          .report = report_fault,
                          .limits = {.memory_pages = 1,
                                     .state_bytes = 256,
                                     .stack_bytes = 1024,
                                     .commands_per_event = 16,
                                     .fuel_per_event = 1000,
                                     .steps_per_event = 100000}};
    MoaError error = {};
    MoaRuntime *runtime = moa_runtime_new(&host, table_text.at, table_text.size, &error);
    for (uint32_t i = 0; runtime != nullptr && i < table->module_count; i++) {
        const HostModule *module = &table->modules[i];
        for (uint32_t j = 0; j < module->function_count; j++) {
            const HostFunction *function = &module->functions[j];
            Bound *bound = arena_take(owner->arena, 1, sizeof *bound);
            *bound = (Bound){owner, function,
                             text_format(owner->arena, "%.*s::%.*s", (int)module->name.size, module->name.at,
                                         (int)function->name.size, function->name.at)};
            const char *name = text_copy(owner->arena, function->name).at;
            const bool good = function->is_command
                                  ? moa_bind_command(runtime, module->versioned.at, name, take_command, bound, &error)
                                  : moa_bind_query(runtime, module->versioned.at, name, answer, bound, &error);
            if (!good) {
                fail(owner, "a function cannot be bound", text_of(error.text));
            }
        }
    }
    return runtime;
}

static void check_state(Case *owner, const LayoutEntity *entity, const MoaInstance *instance, const Json *wanted) {
    const Type whole = {
        .kind = TYPE_STRUCT, .size = entity->size, .fields = entity->fields, .count = entity->field_count};
    uint8_t *expected = arena_take(owner->arena, entity->size, 1);
    size_t size = 0;
    const uint8_t *found = moa_state(instance, &size);
    if (!put_json(&whole, wanted, expected) || size != entity->size) {
        fail(owner, "the case does not list the state of", entity->name);
        return;
    }
    bool same = true;
    for (uint32_t i = 0; i < entity->field_count; i++) {
        const TypeField *field = &entity->fields[i];
        if (memcmp(expected + field->offset, found + field->offset, field->type->size) != 0) {
            fail(owner, "another state in", field->name);
            same = false;
        }
    }
    if (same && memcmp(expected, found, size) != 0) {
        fail(owner, "the unused bytes are not 0 in the state of", entity->name);
    }
}

static const HostEvent *find_event(const Package *package, Text name) {
    const HostEvent *event = nullptr;
    for (size_t i = 0; i < package->request_count && event == nullptr; i++) {
        event = module_event(package->requests[i], name);
    }
    return event;
}

static void run_event(Case *owner, MoaRuntime *runtime, MoaInstance *instance, const HostEvent *event,
                      const Json *entry) {
    MoaValue args[MAX_ARGS] = {};
    size_t count = 0;
    for (const Json *arg = json_get(entry, "args")->first; arg != nullptr && count < event->param_count;
         arg = arg->next) {
        args[count] = value_of(owner, event->params[count].type, arg);
        count++;
    }
    owner->command = json_get(entry, "commands")->first;
    const char *name = text_copy(owner->arena, event->name).at;
    const MoaOutcome outcome = moa_send(instance, moa_event(runtime, event->module->versioned.at, name), args, count);
    if (outcome.status != MOA_DONE) {
        fail(owner, "the handler did not end well for", event->name);
    }
    if (owner->command != nullptr) {
        fail(owner, "a command is missing after", event->name);
    }
    const int64_t fuel = json_get(entry, "fuel")->integer;
    if (outcome.fuel != (uint64_t)fuel) {
        (void)fprintf(stderr, "case_test: %s, event %zu: %llu fuel, expected %lld\n", owner->name, owner->event,
                      (unsigned long long)outcome.fuel, (long long)fuel);
        owner->failures++;
    }
}

// The entity of the case in a module, or null with a failure.
static const LayoutEntity *read_layout(Case *owner, const Package *package, Text wasm) {
    Module *module = arena_take(owner->arena, 1, sizeof *module);
    Problem why = {};
    if (!module_read(owner->arena, wasm, package->table, module, &why)) {
        fail(owner, "the module is refused:", text_of(why.text));
        return nullptr;
    }
    const Text name = json_get(owner->root, "entity")->text;
    for (uint32_t i = 0; i < module->layout.entity_count; i++) {
        if (text_equal(module->layout.entities[i].name, name)) {
            return &module->layout.entities[i];
        }
    }
    fail(owner, "the module has no entity", name);
    return nullptr;
}

static const char *const *list_grants(const Case *owner, const Package *package) {
    const char **grants = (const char **)arena_take(owner->arena, package->request_count, sizeof *grants);
    for (size_t i = 0; i < package->request_count; i++) {
        grants[i] = package->requests[i]->versioned.at;
    }
    return grants;
}

static void run_case(Case *owner, Text table_text, const Package *package, Text wasm) {
    MoaError error = {};
    const Text entity_name = json_get(owner->root, "entity")->text;
    const LayoutEntity *entity = read_layout(owner, package, wasm);
    const char *const *grants = list_grants(owner, package);
    MoaRuntime *runtime = new_host(owner, table_text, package->table);
    MoaModule *loaded = runtime == nullptr
                            ? nullptr
                            : moa_module_load(runtime, wasm.at, wasm.size, grants, package->request_count, &error);
    MoaInstance *instance =
        loaded == nullptr ? nullptr : moa_attach(loaded, text_copy(owner->arena, entity_name).at, SELF, &error);
    if (instance == nullptr || entity == nullptr) {
        fail(owner, "nothing runs:", text_of(error.text));
        moa_runtime_free(runtime);
        return;
    }
    for (const Json *entry = json_get(owner->root, "events")->first; entry != nullptr; entry = entry->next) {
        owner->event++;
        const Text name = json_get(entry, "event")->text;
        const HostEvent *event = find_event(package, name);
        if (event == nullptr || event->param_count > MAX_ARGS) {
            fail(owner, "the host has no event", name);
            continue;
        }
        run_event(owner, runtime, instance, event, entry);
        check_state(owner, entity, instance, json_get(entry, "state"));
    }
    moa_runtime_free(runtime);
}

// Attaches an entity with each listed state. Entity 1 is the first.
static MoaInstance **attach_all(Case *owner, MoaModule *module, const LayoutEntity *entity, const Json *entries) {
    const Type whole = {
        .kind = TYPE_STRUCT, .size = entity->size, .fields = entity->fields, .count = entity->field_count};
    const char *name = text_copy(owner->arena, entity->name).at;
    MoaInstance **out = (MoaInstance **)arena_take(owner->arena, entries->count, sizeof *out);
    size_t next = 0;
    for (const Json *entry = entries->first; entry != nullptr; entry = entry->next) {
        MoaError error = {};
        uint8_t *state = arena_take(owner->arena, entity->size, 1);
        out[next] = moa_attach(module, name, next + 1, &error);
        if (out[next] == nullptr || !put_json(&whole, json_get(entry, "before"), state) ||
            !moa_state_restore(out[next], state, entity->size, false)) {
            fail(owner, "the case does not list the old state of", entity->name);
            return nullptr;
        }
        next++;
    }
    return out;
}

static void check_dropped(Case *owner, const MoaReload *report, const Json *wanted) {
    size_t next = 0;
    for (const Json *entry = wanted->first; entry != nullptr; entry = entry->next) {
        const Text field = json_get(entry, "field")->text;
        if (next >= report->dropped_count || !text_is(field, report->dropped[next].field) ||
            report->dropped[next].count != (size_t)json_get(entry, "count")->integer) {
            fail(owner, "the report does not name the dropped field", field);
        }
        next++;
    }
    for (; next < report->dropped_count; next++) {
        fail(owner, "the case does not list the dropped field", text_of(report->dropped[next].field));
    }
}

static void run_reload(Case *owner, Text table_text, const Package *package, Text first, Text second) {
    MoaError error = {};
    const bool swaps = text_is(json_get(owner->root, "result")->text, "Swapped");
    const Json *entries = json_get(owner->root, "entities");
    const LayoutEntity *old = read_layout(owner, package, first);
    const LayoutEntity *now = swaps ? read_layout(owner, package, second) : old;
    const char *const *grants = list_grants(owner, package);
    MoaRuntime *runtime = old == nullptr || now == nullptr ? nullptr : new_host(owner, table_text, package->table);
    MoaModule *module = runtime == nullptr
                            ? nullptr
                            : moa_module_load(runtime, first.at, first.size, grants, package->request_count, &error);
    MoaInstance **instances = module == nullptr ? nullptr : attach_all(owner, module, old, entries);
    if (instances == nullptr) {
        fail(owner, "nothing runs:", text_of(error.text));
        moa_runtime_free(runtime);
        return;
    }
    const MoaReload report =
        moa_module_reload(module, second.at, second.size, grants, package->request_count, MOA_SESSION_LOCAL);
    const int64_t code = swaps ? 0 : json_get(owner->root, "code")->integer;
    if ((report.result == MOA_SWAPPED) != swaps || report.error.code != code || report.entities != entries->count) {
        fail(owner, "another end of the reload:", text_of(report.error.text));
    } else {
        for (const Json *entry = entries->first; entry != nullptr; entry = entry->next) {
            check_state(owner, now, instances[owner->event], json_get(entry, swaps ? "after" : "before"));
            owner->event++;
        }
        if (swaps) {
            check_dropped(owner, &report, json_get(owner->root, "dropped"));
        }
    }
    moa_runtime_free(runtime);
}

// Compiles twice, since the same source must give the same bytes.
static bool compile_twice(Case *owner, Text source, const Package *package, Text *wasm) {
    Diagnostics found = {};
    Text again = {};
    const bool good = moa_compile(owner->arena, source, package, &found, wasm) &&
                      moa_compile(owner->arena, source, package, &found, &again);
    for (size_t i = 0; i < found.count; i++) {
        (void)fprintf(stderr, "case_test: %s:%u: MOA%d %s\n", owner->name, found.items[i].line, found.items[i].code,
                      found.items[i].text.at);
    }
    if (good && !text_equal(*wasm, again)) {
        fail(owner, "two builds differ", text_of(""));
    }
    owner->failures += good ? 0 : 1;
    return good;
}

static int run_file(const char *folder, Text name, Text table_text, const Package *package) {
    Arena arena = {};
    Problem why = {};
    Case owner = {.arena = &arena, .name = text_copy(&arena, name).at};
    const Text source = read_text_file(&arena, text_format(&arena, "%s/%s.moa", folder, owner.name).at);
    const Text json = read_text_file(&arena, text_format(&arena, "%s/%s.expect.json", folder, owner.name).at);
    Text wasm = {};
    owner.root = json_read(&arena, json, &why);
    if (owner.root == nullptr) {
        fail(&owner, "the case is not valid:", text_of(why.text));
    } else if (compile_twice(&owner, source, package, &wasm)) {
        if (text_is(json_get(owner.root, "kind")->text, "Reload")) {
            const Text next = read_text_file(&arena, text_format(&arena, "%s/%s.next.moa", folder, owner.name).at);
            Text second = {};
            if (compile_twice(&owner, next, package, &second)) {
                run_reload(&owner, table_text, package, wasm, second);
            }
        } else {
            run_case(&owner, table_text, package, wasm);
        }
    }
    (void)printf("case_test: %s/%s: %zu events or entities, %zu bytes of wasm, %d failures\n", folder, owner.name,
                 owner.event, wasm.size, owner.failures);
    arena_free(&arena);
    return owner.failures;
}

static bool ends_with(Text name, const char *end) {
    const Text wanted = text_of(end);
    return name.size > wanted.size && memcmp(name.at + name.size - wanted.size, wanted.at, wanted.size) == 0;
}

static int run_package(const char *folder, int *cases) {
    Arena arena = {};
    HostTable table = {};
    Package package = {};
    Problem why = {};
    const Text table_text = read_text_file(&arena, text_format(&arena, "%s/moa.capabilities.json", folder).at);
    const Text manifest = read_text_file(&arena, text_format(&arena, "%s/moa.json", folder).at);
    int failures = 0;
    DIR *entries = opendir(folder);
    if (entries == nullptr || !table_read(&arena, table_text, &table, &why) ||
        !package_read(&arena, manifest, &table, &package, &why)) {
        (void)fprintf(stderr, "case_test: %s: %s\n", folder, why.text);
        failures = 1;
    } else {
        // NOLINTNEXTLINE(concurrency-mt-unsafe)
        for (const struct dirent *entry = readdir(entries); entry != nullptr; entry = readdir(entries)) {
            const Text name = text_of(entry->d_name);
            // The second version of a file belongs to the case of the first.
            if (ends_with(name, ".moa") && !ends_with(name, ".next.moa")) {
                failures += run_file(folder, (Text){name.at, name.size - 4}, table_text, &package);
                *cases += 1;
            }
        }
    }
    if (entries != nullptr) {
        (void)closedir(entries);
    }
    arena_free(&arena);
    return failures;
}

int main(int argc, char **argv) {
    int failures = 0;
    int cases = 0;
    for (int i = 1; i < argc; i++) {
        failures += run_package(argv[i], &cases);
    }
    if (cases == 0) {
        (void)fputs("usage: case_test <package>...\n", stderr);
        return 2;
    }
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
