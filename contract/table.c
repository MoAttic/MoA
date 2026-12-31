#include "table.h"

#include "json.h"

enum { BAD_FILE = 4005, MAX_COST = 1000000000 };

typedef struct {
    Arena *arena;
    Problem *why;
    HostTable *table;
    HostModule *module; // the one that is read
} TableReader;

static bool is_letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool is_name(Text text) {
    bool valid = text.size > 0 && is_letter(text.at[0]);
    for (size_t i = 0; valid && i < text.size; i++) {
        valid = is_letter(text.at[i]) || (text.at[i] >= '0' && text.at[i] <= '9');
    }
    return valid;
}

static bool is_path(Text text) {
    size_t start = 0;
    for (size_t i = 0; i + 1 < text.size; i++) {
        if (text.at[i] == ':' && text.at[i + 1] == ':') {
            if (!is_name((Text){text.at + start, i - start})) {
                return false;
            }
            start = i + 2;
        }
    }
    return is_name((Text){text.at + start, text.size - start});
}

static bool read_name(const TableReader *in, const Json *entry, Text *out) {
    const Json *name = json_get(entry, "name");
    if (name->kind != JSON_STRING || !is_name(name->text)) {
        return problem_set(in->why, BAD_FILE, "an entry of the host table has no valid name");
    }
    *out = name->text;
    return true;
}

static bool check_doc(const TableReader *in, const Json *entry, Text name) {
    const Json *doc = json_get(entry, "doc");
    return (doc->kind == JSON_STRING && doc->text.size > 0) ||
           problem_set(in->why, BAD_FILE, "%.*s has no doc in the host table", (int)name.size, name.at);
}

// Reads pairs of a name and a type. Structs are allowed for the parameters of a function alone.
static bool read_typed(const TableReader *in, const Json *list, Text owner, bool for_function, const TypeField **out,
                       uint32_t *count) {
    if (list->kind != JSON_ARRAY) {
        return problem_set(in->why, BAD_FILE, "%.*s has no list of names and types", (int)owner.size, owner.at);
    }
    TypeField *fields = arena_take(in->arena, list->count, sizeof *fields);
    uint32_t used = 0;
    for (const Json *pair = list->first; pair != nullptr; pair = pair->next) {
        const Json *name = pair->kind == JSON_ARRAY && pair->count == 2 ? pair->first : nullptr;
        if (name == nullptr || name->kind != JSON_STRING || !is_name(name->text) || name->next->kind != JSON_STRING) {
            return problem_set(in->why, BAD_FILE, "%.*s has an entry that is no name with a type", (int)owner.size,
                               owner.at);
        }
        for (uint32_t i = 0; i < used; i++) {
            if (text_equal(fields[i].name, name->text)) {
                return problem_set(in->why, BAD_FILE, "%.*s repeats the name %.*s", (int)owner.size, owner.at,
                                   (int)name->text.size, name->text.at);
            }
        }
        const Text wanted = name->next->text;
        const Type *type = type_named(wanted);
        if (type == nullptr && for_function) {
            type = module_struct(in->module, wanted);
        }
        if (type == nullptr || (type->kind == TYPE_STR && !for_function)) {
            return problem_set(in->why, BAD_FILE, "%.*s cannot use the type %.*s here", (int)owner.size, owner.at,
                               (int)wanted.size, wanted.at);
        }
        fields[used++] = (TypeField){.name = name->text, .type = type};
    }
    *out = fields;
    *count = used;
    return true;
}

static bool read_structs(const TableReader *in, const Json *list) {
    static const char *const KEYS[] = {"name", "fields", "doc", nullptr};
    Type *structs = arena_take(in->arena, list->count, sizeof *structs);
    in->module->structs = structs;
    for (const Json *entry = list->first; entry != nullptr; entry = entry->next) {
        Type *type = &structs[in->module->struct_count];
        type->kind = TYPE_STRUCT;
        if (!json_has_keys(entry, "a struct of the host table", KEYS, in->why) || !read_name(in, entry, &type->name) ||
            !check_doc(in, entry, type->name)) {
            return false;
        }
        const int size = (int)type->name.size;
        if (type_named(type->name) != nullptr || module_struct(in->module, type->name) != nullptr) {
            return problem_set(in->why, BAD_FILE, "the type %.*s stands twice", size, type->name.at);
        }
        const TypeField *fields = nullptr;
        if (!read_typed(in, json_get(entry, "fields"), type->name, false, &fields, &type->count)) {
            return false;
        }
        TypeField *laid = arena_take(in->arena, type->count, sizeof *laid);
        for (uint32_t i = 0; i < type->count; i++) {
            laid[i] = fields[i];
        }
        type->fields = laid;
        if (type->count == 0 || !type_lay_fields(laid, type->count, &type->size, &type->align)) {
            return problem_set(in->why, BAD_FILE, "the struct %.*s has no field or is too large", size, type->name.at);
        }
        in->module->struct_count++;
    }
    return true;
}

static bool read_result(const TableReader *in, const Json *returns, HostFunction *out) {
    const int size = (int)out->name.size;
    out->result = type_scalar(TYPE_NONE);
    if (out->is_command) {
        return returns->kind == JSON_NULL ||
               problem_set(in->why, BAD_FILE, "the command %.*s has a result", size, out->name.at);
    }
    const Type *type = nullptr;
    if (returns->kind == JSON_STRING) {
        type = type_named(returns->text);
        type = type != nullptr ? type : module_struct(in->module, returns->text);
    }
    if (type == nullptr || type->kind == TYPE_STR) {
        return problem_set(in->why, BAD_FILE, "the query %.*s has no valid result", size, out->name.at);
    }
    out->result = type;
    return true;
}

static bool read_functions(const TableReader *in, const Json *list) {
    static const char *const KEYS[] = {"name", "kind", "cost", "accepts_dead", "params", "returns", "doc", nullptr};
    HostFunction *functions = arena_take(in->arena, list->count, sizeof *functions);
    in->module->functions = functions;
    for (const Json *entry = list->first; entry != nullptr; entry = entry->next) {
        HostFunction *out = &functions[in->module->function_count];
        out->module = in->module;
        if (!json_has_keys(entry, "a function of the host table", KEYS, in->why) || !read_name(in, entry, &out->name) ||
            !check_doc(in, entry, out->name)) {
            return false;
        }
        const Json *kind = json_get(entry, "kind");
        const Json *cost = json_get(entry, "cost");
        const Json *dead = json_get(entry, "accepts_dead");
        out->is_command = kind->kind == JSON_STRING && text_is(kind->text, "Command");
        const bool is_query = kind->kind == JSON_STRING && text_is(kind->text, "Query");
        if ((!out->is_command && !is_query) || cost->kind != JSON_INTEGER || cost->integer < 0 ||
            cost->integer > MAX_COST || dead->kind != JSON_BOOL ||
            module_function(in->module, out->name) != nullptr || module_struct(in->module, out->name) != nullptr) {
            return problem_set(in->why, BAD_FILE, "%.*s stands twice or has a wrong kind, cost or accepts_dead",
                               (int)out->name.size, out->name.at);
        }
        out->cost = (uint32_t)cost->integer;
        out->accepts_dead = dead->truth;
        if (!read_typed(in, json_get(entry, "params"), out->name, true, &out->params, &out->param_count) ||
            !read_result(in, json_get(entry, "returns"), out)) {
            return false;
        }
        out->id = in->table->function_count++;
        in->module->function_count++;
    }
    return true;
}

static bool read_events(const TableReader *in, const Json *list) {
    static const char *const KEYS[] = {"name", "params", "doc", nullptr};
    HostEvent *events = arena_take(in->arena, list->count, sizeof *events);
    in->module->events = events;
    for (const Json *entry = list->first; entry != nullptr; entry = entry->next) {
        HostEvent *out = &events[in->module->event_count];
        out->module = in->module;
        if (!json_has_keys(entry, "an event of the host table", KEYS, in->why) || !read_name(in, entry, &out->name) ||
            !check_doc(in, entry, out->name) ||
            !read_typed(in, json_get(entry, "params"), out->name, false, &out->params, &out->param_count)) {
            return false;
        }
        if (module_event(in->module, out->name) != nullptr) {
            return problem_set(in->why, BAD_FILE, "the event %.*s stands twice", (int)out->name.size, out->name.at);
        }
        out->id = in->table->event_count++;
        in->module->event_count++;
    }
    return true;
}

static bool read_module(TableReader *in, const Json *entry) {
    static const char *const KEYS[] = {"name", "version", "structs", "functions", "events", nullptr};
    if (!json_has_keys(entry, "a module of the host table", KEYS, in->why)) {
        return false;
    }
    const Json *name = json_get(entry, "name");
    const Json *version = json_get(entry, "version");
    if (name->kind != JSON_STRING || !is_path(name->text) || version->kind != JSON_INTEGER || version->integer < 1 ||
        version->integer > INT32_MAX) {
        return problem_set(in->why, BAD_FILE, "a module of the host table has no valid name and version");
    }
    in->module->name = name->text;
    in->module->versioned =
        text_format(in->arena, "%.*s@%d", (int)name->text.size, name->text.at, (int)version->integer);
    const Json *structs = json_get(entry, "structs");
    const Json *functions = json_get(entry, "functions");
    const Json *events = json_get(entry, "events");
    if (structs->kind != JSON_ARRAY || functions->kind != JSON_ARRAY || events->kind != JSON_ARRAY) {
        return problem_set(in->why, BAD_FILE, "structs, functions and events of %.*s are lists", (int)name->text.size,
                           name->text.at);
    }
    if (table_module(in->table, in->module->versioned) != nullptr) {
        return problem_set(in->why, BAD_FILE, "the host table repeats %.*s", (int)in->module->versioned.size,
                           in->module->versioned.at);
    }
    return read_structs(in, structs) && read_functions(in, functions) && read_events(in, events);
}

bool table_read(Arena *arena, Text json, HostTable *out, Problem *why) {
    static const char *const KEYS[] = {"schema", "modules", nullptr};
    *out = (HostTable){};
    const Json *root = json_read(arena, json, why);
    if (root == nullptr || !json_has_keys(root, "the host table", KEYS, why)) {
        return false;
    }
    const Json *schema = json_get(root, "schema");
    const Json *modules = json_get(root, "modules");
    if (schema->kind != JSON_STRING || !text_is(schema->text, "moa.capabilities/1") || modules->kind != JSON_ARRAY) {
        return problem_set(why, BAD_FILE, "the host table is not of the schema moa.capabilities/1");
    }
    HostModule *list = arena_take(arena, modules->count, sizeof *list);
    out->modules = list;
    TableReader in = {.arena = arena, .why = why, .table = out};
    for (const Json *entry = modules->first; entry != nullptr; entry = entry->next) {
        in.module = &list[out->module_count];
        if (!read_module(&in, entry)) {
            return false;
        }
        out->module_count++;
    }
    return true;
}

const HostModule *table_module(const HostTable *table, Text versioned) {
    for (uint32_t i = 0; i < table->module_count; i++) {
        if (text_equal(table->modules[i].versioned, versioned)) {
            return &table->modules[i];
        }
    }
    return nullptr;
}

const HostFunction *module_function(const HostModule *module, Text name) {
    for (uint32_t i = 0; i < module->function_count; i++) {
        if (text_equal(module->functions[i].name, name)) {
            return &module->functions[i];
        }
    }
    return nullptr;
}

const HostEvent *module_event(const HostModule *module, Text name) {
    for (uint32_t i = 0; i < module->event_count; i++) {
        if (text_equal(module->events[i].name, name)) {
            return &module->events[i];
        }
    }
    return nullptr;
}

const Type *module_struct(const HostModule *module, Text name) {
    for (uint32_t i = 0; i < module->struct_count; i++) {
        if (text_equal(module->structs[i].name, name)) {
            return &module->structs[i];
        }
    }
    return nullptr;
}
