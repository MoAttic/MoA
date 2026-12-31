// Reads the sections of a module and holds them against the module contract.
#include "verify.h"

#include <string.h>

enum {
    SECTION_CUSTOM = 0,
    SECTION_TYPE = 1,
    SECTION_IMPORT = 2,
    SECTION_FUNCTION = 3,
    SECTION_MEMORY = 5,
    SECTION_GLOBAL = 6,
    SECTION_EXPORT = 7,
    SECTION_CODE = 10,
    SECTION_DATA = 11,
    SECTION_COUNT = 12,
    EXPORT_FUNCTION = 0,
    EXPORT_MEMORY = 2,
    EXPORT_GLOBAL = 3,
    MAX_PARAMS = 256,
    MAX_EXPORTS = 4096,
    MAX_MODULE_BYTES = 4194304,
    MAX_FUNCTIONS = 16384,
    BAD_MODULE = 5005,
    NO_HOST_NAME = 4001,
    NO_HOST_VERSION = 4003,
};

typedef struct {
    Text name;
    unsigned kind;
    uint32_t index;
    bool used;
} Export;

typedef struct {
    Verifier common;
    const uint8_t *file;
    Reader sections[SECTION_COUNT];
    Reader layout;
    Reader imports;
    Reader lines;
    Export *exports;
    uint32_t export_count;
    bool *used_modules;
} ModuleReader;

static bool fail(const ModuleReader *in, const char *what) {
    return problem_set(in->common.why, BAD_MODULE, "the module is refused: %s", what);
}

static bool at_end(const Reader *in) {
    return !in->failed && in->at == in->end;
}

// Splits the file. An absent section stays empty.
static bool split_sections(ModuleReader *in, Text bytes) {
    static const uint8_t HEADER[] = {0, 'a', 's', 'm', 1, 0, 0, 0};
    if (bytes.size < sizeof HEADER || bytes.size > MAX_MODULE_BYTES || memcmp(bytes.at, HEADER, sizeof HEADER) != 0) {
        return fail(in, "it is no WebAssembly module of version 1");
    }
    Reader file = {.at = in->file + sizeof HEADER, .end = in->file + bytes.size};
    unsigned last = SECTION_CUSTOM;
    while (!at_end(&file)) {
        const unsigned id = read_byte(&file);
        Reader body = read_part(&file, read_u32(&file));
        if (file.failed) {
            return fail(in, "a section is cut off");
        }
        if (id != SECTION_CUSTOM) {
            const bool known = id < SECTION_COUNT && id != 4 && id != 8 && id != 9;
            if (!known || id <= last) {
                return fail(in, "it has a table, a start function or a section out of order");
            }
            last = id;
            in->sections[id] = body;
            continue;
        }
        const Text name = read_text(&body);
        Reader *slot = nullptr;
        if (text_is(name, "moa.layout")) {
            slot = &in->layout;
        } else if (text_is(name, "moa.imports")) {
            slot = &in->imports;
        } else if (text_is(name, "moa.lines")) {
            slot = &in->lines;
        }
        if (body.failed || (slot != nullptr && slot->at != nullptr)) {
            return fail(in, "a custom section is malformed or stands twice");
        }
        if (slot != nullptr) {
            *slot = body;
        }
    }
    return (in->layout.at != nullptr && in->imports.at != nullptr && in->lines.at != nullptr) ||
           fail(in, "a section of moa.layout, moa.imports and moa.lines is missing");
}

static bool read_value_types(ModuleReader *in, Reader *section, WasmType *out, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        const unsigned type = read_byte(section);
        if (type < WASM_F64 || type > WASM_I32) {
            return fail(in, "a function type uses a type outside i32, i64, f32 and f64");
        }
        out[i] = (WasmType)type;
    }
    return true;
}

static bool read_types(ModuleReader *in) {
    Reader *section = &in->sections[SECTION_TYPE];
    const uint32_t count = section->at == nullptr ? 0 : read_count(section);
    WasmSignature *types = arena_take(in->common.arena, count, sizeof *types);
    for (uint32_t i = 0; i < count; i++) {
        WasmType result[1] = {WASM_NONE};
        const bool is_function = read_byte(section) == 0x60;
        const uint32_t params = read_count(section);
        if (!is_function || section->failed || params > MAX_PARAMS) {
            return fail(in, "a function type is malformed");
        }
        WasmType *list = arena_take(in->common.arena, params, sizeof *list);
        if (!read_value_types(in, section, list, params)) {
            return false;
        }
        const uint32_t results = read_count(section);
        if (results > 1 || !read_value_types(in, section, result, results)) {
            return fail(in, "a function has more than one result");
        }
        types[i] = (WasmSignature){list, params, result[0]};
    }
    in->common.types = types;
    in->common.type_count = count;
    return section->at == nullptr || at_end(section) || fail(in, "the type section is malformed");
}

static bool read_imports(ModuleReader *in, const HostTable *table) {
    Module *module = in->common.module;
    Reader *section = &in->sections[SECTION_IMPORT];
    const uint32_t count = section->at == nullptr ? 0 : read_count(section);
    const HostFunction **imports = (const HostFunction **)arena_take(in->common.arena, count, sizeof *imports);
    WasmSignature *signatures = arena_take(in->common.arena, count, sizeof *signatures);
    in->common.import_types = signatures;
    for (uint32_t i = 0; i < count; i++) {
        const Text from = read_text(section);
        const Text name = read_text(section);
        const unsigned kind = read_byte(section);
        const uint32_t type = read_u32(section);
        if (section->failed || kind != EXPORT_FUNCTION || type >= in->common.type_count) {
            return fail(in, "it imports something other than a function");
        }
        const HostModule *host = table_module(table, from);
        if (host == nullptr) {
            return problem_set(in->common.why, NO_HOST_VERSION, "the host does not offer the module %.*s",
                               (int)from.size, from.at);
        }
        imports[i] = module_function(host, name);
        if (imports[i] == nullptr) {
            return problem_set(in->common.why, NO_HOST_NAME, "the host has no function %.*s in %.*s", (int)name.size,
                               name.at, (int)from.size, from.at);
        }
        const WasmSignature wanted =
            signature_of(in->common.arena, false, imports[i]->params, imports[i]->param_count, imports[i]->result);
        if (!wasm_signature_equal(&wanted, &in->common.types[type])) {
            return problem_set(in->common.why, NO_HOST_VERSION, "the function %.*s of %.*s has another signature",
                               (int)name.size, name.at, (int)from.size, from.at);
        }
        signatures[i] = wanted;
        in->used_modules[host - table->modules] = true;
    }
    module->imports = imports;
    module->import_count = count;
    return section->at == nullptr || at_end(section) || fail(in, "the import section is malformed");
}

static bool read_functions(ModuleReader *in) {
    Reader *section = &in->sections[SECTION_FUNCTION];
    const uint32_t count = section->at == nullptr ? 0 : read_count(section);
    if (count > MAX_FUNCTIONS) {
        return fail(in, "it has more than 16384 functions");
    }
    ModuleFunction *functions = arena_take(in->common.arena, count, sizeof *functions);
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t type = read_u32(section);
        if (section->failed || type >= in->common.type_count) {
            return fail(in, "a function has no type");
        }
        functions[i].type = in->common.types[type];
    }
    in->common.functions = functions;
    in->common.module->functions = functions;
    in->common.module->function_count = count;
    return section->at == nullptr || at_end(section) || fail(in, "the function section is malformed");
}

static bool read_memory_and_globals(ModuleReader *in) {
    Reader *memory = &in->sections[SECTION_MEMORY];
    const bool one = read_u32(memory) == 1 && read_byte(memory) == 1;
    const uint32_t least = read_u32(memory);
    const uint32_t most = read_u32(memory);
    if (!at_end(memory) || !one || least != most || least == 0 || least > WASM_PAGE_BYTES / 2) {
        return fail(in, "it does not have one memory with its minimum equal to its maximum");
    }
    in->common.module->pages = least;
    static const uint8_t GLOBALS[] = {2, WASM_I64, 1, OP_I64_CONST, 0, OP_END, WASM_I32, 1, OP_I32_CONST, 0, OP_END};
    const Reader globals = in->sections[SECTION_GLOBAL];
    return ((size_t)(globals.end - globals.at) == sizeof GLOBALS && memcmp(globals.at, GLOBALS, sizeof GLOBALS) == 0) ||
           fail(in, "its globals are not moa.fuel and moa.fault");
}

static bool read_exports(ModuleReader *in) {
    Reader *section = &in->sections[SECTION_EXPORT];
    in->export_count = read_count(section);
    if (in->export_count > MAX_EXPORTS) {
        return fail(in, "it has more than 4096 exports");
    }
    in->exports = arena_take(in->common.arena, in->export_count, sizeof *in->exports);
    for (uint32_t i = 0; i < in->export_count; i++) {
        in->exports[i].name = read_text(section);
        in->exports[i].kind = read_byte(section);
        in->exports[i].index = read_u32(section);
        for (uint32_t j = 0; j < i; j++) {
            if (text_equal(in->exports[i].name, in->exports[j].name)) {
                return fail(in, "an export stands twice");
            }
        }
    }
    return at_end(section) || fail(in, "the export section is malformed");
}

static bool read_data(ModuleReader *in) {
    Module *module = in->common.module;
    Reader *section = &in->sections[SECTION_DATA];
    const uint32_t count = section->at == nullptr ? 0 : read_count(section);
    DataSegment *data = arena_take(in->common.arena, count, sizeof *data);
    for (uint32_t i = 0; i < count; i++) {
        const unsigned mode = read_byte(section);
        const unsigned op = read_byte(section);
        const int64_t at = read_signed(section, 32);
        const bool ended = read_byte(section) == OP_END;
        const Text bytes = read_text(section);
        if (section->failed || mode != 0 || op != OP_I32_CONST || !ended || at < 0 ||
            (uint64_t)at + bytes.size > (uint64_t)module->pages * WASM_PAGE_BYTES) {
            return fail(in, "a data segment is passive or outside the memory");
        }
        data[i] = (DataSegment){(uint32_t)at, (uint32_t)bytes.size, (const uint8_t *)bytes.at};
    }
    module->data = data;
    module->data_count = count;
    return section->at == nullptr || at_end(section) || fail(in, "the data section is malformed");
}

static bool read_code(ModuleReader *in) {
    Module *module = in->common.module;
    Reader *section = &in->sections[SECTION_CODE];
    const uint32_t count = section->at == nullptr ? 0 : read_count(section);
    if (section->failed || count != module->function_count) {
        return fail(in, "the code section does not fit the function section");
    }
    for (uint32_t i = 0; i < count; i++) {
        const Reader body = read_part(section, read_u32(section));
        if (section->failed || !verify_function(&in->common, body, (uint32_t)(body.at - in->file), i)) {
            return section->failed ? fail(in, "a function body is cut off") : false;
        }
    }
    module->code = in->common.code;
    module->offsets = in->common.offsets;
    module->code_count = in->common.code_count;
    return (section->at == nullptr || at_end(section) || fail(in, "the code section is malformed")) &&
           verify_calls(&in->common);
}

// The section must say of each import what the host table says, so a changed cost never goes unseen.
static bool check_import_section(ModuleReader *in) {
    const Module *module = in->common.module;
    const Layout *layout = &module->layout;
    Reader *section = &in->imports;
    if (read_u32(section) != module->import_count) {
        return fail(in, "moa.imports does not name each import");
    }
    for (uint32_t i = 0; i < module->import_count; i++) {
        const HostFunction *function = module->imports[i];
        const bool named = text_equal(read_text(section), function->module->versioned) &&
                           text_equal(read_text(section), function->name);
        const bool command = read_byte(section) == 1;
        const uint32_t cost = read_u32(section);
        const uint32_t count = read_count(section);
        if (section->failed || !named || command != function->is_command || cost != function->cost ||
            count != function->param_count) {
            return problem_set(in->common.why, NO_HOST_VERSION, "the function %.*s has another kind or cost",
                               (int)function->name.size, function->name.at);
        }
        for (uint32_t j = 0; j <= count; j++) {
            const Type *type = j < count ? function->params[j].type : function->result;
            const unsigned kind = read_byte(section);
            const uint32_t index = kind == TYPE_STRUCT ? read_u32(section) : 0;
            const bool fits = kind == TYPE_STRUCT && type->kind == TYPE_STRUCT
                                  ? index < layout->type_count && type_same_shape(layout->types[index], type)
                                  : kind == (unsigned)type->kind;
            if (section->failed || !fits) {
                return problem_set(in->common.why, NO_HOST_VERSION, "the function %.*s has another signature",
                                   (int)function->name.size, function->name.at);
            }
        }
    }
    return at_end(section) || fail(in, "moa.imports is malformed");
}

static Export *find_export(ModuleReader *in, Text name, unsigned kind) {
    for (uint32_t i = 0; i < in->export_count; i++) {
        if (in->exports[i].kind == kind && text_equal(in->exports[i].name, name)) {
            in->exports[i].used = true;
            return &in->exports[i];
        }
    }
    return nullptr;
}

// Gives the function plus 1, or 0 when no export has the name and the signature.
static uint32_t find_entry(ModuleReader *in, Text name, const TypeField *params, uint32_t count) {
    const Module *module = in->common.module;
    const Export *found = find_export(in, name, EXPORT_FUNCTION);
    if (found == nullptr || found->index < module->import_count ||
        found->index - module->import_count >= module->function_count) {
        return 0;
    }
    const uint32_t index = found->index - module->import_count;
    const WasmSignature wanted = signature_of(in->common.arena, true, params, count, type_scalar(TYPE_NONE));
    return wasm_signature_equal(&wanted, &module->functions[index].type) ? index + 1 : 0;
}

static bool link_entity(ModuleReader *in, const HostTable *table, const LayoutEntity *entity, uint32_t *handlers,
                        uint32_t *migrations) {
    Arena *arena = in->common.arena;
    const int size = (int)entity->name.size;
    for (uint32_t i = 0; i < entity->handler_count; i++) {
        const Text event = entity->handlers[i].event;
        const HostModule *host = table_module(table, entity->handlers[i].module);
        const HostEvent *known = host == nullptr ? nullptr : module_event(host, event);
        if (known == nullptr) {
            return problem_set(in->common.why, NO_HOST_NAME, "the host has no event %.*s in %.*s", (int)event.size,
                               event.at, (int)entity->handlers[i].module.size, entity->handlers[i].module.at);
        }
        const Text name = text_format(arena, "%.*s.on_%.*s", size, entity->name.at, (int)event.size, event.at);
        const uint32_t function = find_entry(in, name, known->params, known->param_count);
        if (function == 0 || handlers[known->id] != 0) {
            return problem_set(in->common.why, 4004, "%.*s has other parameters than its event", (int)name.size,
                               name.at);
        }
        handlers[known->id] = function;
        in->used_modules[host - table->modules] = true;
    }
    // The host writes the arguments of a block behind the stack.
    const Module *module = in->common.module;
    const uint64_t args_at = (uint64_t)module->layout.stack_at + module->layout.stack_bytes;
    for (uint32_t i = 0; i < entity->migration_count; i++) {
        const LayoutMigration *block = &entity->migrations[i];
        const Text name = text_format(arena, "%.*s.migrate_%u", size, entity->name.at, i);
        const uint32_t function = find_entry(in, name, block->params, block->count);
        if (function == 0) {
            return fail(in, "a migrate block of moa.layout has no function");
        }
        if (args_at + block->size > (uint64_t)module->pages * WASM_PAGE_BYTES) {
            return fail(in, "the arguments of a migrate block do not fit the memory");
        }
        migrations[entity->first_migration + i] = function - 1;
    }
    return true;
}

static bool link_exports(ModuleReader *in, const HostTable *table) {
    Module *module = in->common.module;
    const Export *memory = find_export(in, text_of("memory"), EXPORT_MEMORY);
    const Export *fuel = find_export(in, text_of("moa.fuel"), EXPORT_GLOBAL);
    const Export *fault = find_export(in, text_of("moa.fault"), EXPORT_GLOBAL);
    if (memory == nullptr || fuel == nullptr || fault == nullptr || memory->index != 0 || fuel->index != GLOBAL_FUEL ||
        fault->index != GLOBAL_FAULT) {
        return fail(in, "it does not export memory, moa.fuel and moa.fault");
    }
    const Layout *layout = &module->layout;
    const uint64_t memory_bytes = (uint64_t)module->pages * WASM_PAGE_BYTES;
    uint32_t *handlers =
        arena_take(in->common.arena, (size_t)layout->entity_count * table->event_count + 1, sizeof *handlers);
    uint32_t *migrations = arena_take(in->common.arena, (size_t)layout->migration_count + 1, sizeof *migrations);
    for (uint32_t i = 0; i < layout->entity_count; i++) {
        const LayoutEntity *entity = &layout->entities[i];
        if ((uint64_t)layout->record_at + entity->size > memory_bytes) {
            return fail(in, "a state does not fit the memory");
        }
        if (!link_entity(in, table, entity, handlers + (size_t)i * table->event_count, migrations)) {
            return false;
        }
    }
    module->handlers = handlers;
    module->migrations = migrations;
    if ((uint64_t)layout->stack_at + layout->stack_bytes > memory_bytes) {
        return fail(in, "the stack does not fit the memory");
    }
    for (uint32_t i = 0; i < in->export_count; i++) {
        if (!in->exports[i].used) {
            return fail(in, "it exports something that moa.layout does not name");
        }
    }
    return true;
}

static bool read_lines(ModuleReader *in) {
    Reader *section = &in->lines;
    const uint32_t count = read_count(section);
    LineEntry *lines = arena_take(in->common.arena, count, sizeof *lines);
    LineEntry last = {};
    for (uint32_t i = 0; i < count; i++) {
        last.offset += read_u32(section);
        last.line += (uint32_t)read_signed(section, 33);
        lines[i] = last;
        if (i > 0 && lines[i].offset < lines[i - 1].offset) {
            return fail(in, "moa.lines is out of order");
        }
    }
    in->common.module->lines = lines;
    in->common.module->line_count = count;
    return at_end(section) || fail(in, "moa.lines is malformed");
}

bool module_read(Arena *arena, Text bytes, const HostTable *table, Module *out, Problem *why) {
    *out = (Module){};
    ModuleReader in = {
        .common = {.arena = arena, .module = out, .why = why},
        .file = (const uint8_t *)bytes.at,
        .used_modules = arena_take(arena, (size_t)table->module_count + 1, sizeof(bool)),
    };
    out->used_modules = in.used_modules;
    return split_sections(&in, bytes) && read_types(&in) && read_imports(&in, table) && read_functions(&in) &&
           read_memory_and_globals(&in) && read_exports(&in) && read_data(&in) && read_code(&in) &&
           layout_read(arena, in.layout, &out->layout, why) && check_import_section(&in) && link_exports(&in, table) &&
           read_lines(&in);
}

uint32_t module_line(const Module *module, uint32_t instruction) {
    const uint32_t offset = instruction < module->code_count ? module->offsets[instruction] : 0;
    uint32_t low = 0;
    uint32_t high = module->line_count;
    while (low < high) {
        const uint32_t middle = low + (high - low) / 2;
        if (module->lines[middle].offset <= offset) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low == 0 ? 0 : module->lines[low - 1].line;
}
