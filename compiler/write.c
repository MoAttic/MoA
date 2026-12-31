// Lays out the memory and writes the sections of the module.
#include "emit.h"

typedef struct {
    Output *out;
    Arena *arena;
    WasmSignature *types;
    uint32_t type_count;
    uint32_t data_at;
    uint32_t stack_at;
    uint32_t stack_bytes;
    LineEntry *lines;
    size_t line_count;
    size_t line_room;
} Writer;

enum { MAX_MEMORY = 268435456, NO_TYPE = 3014 };

static uint64_t aligned(uint64_t value) {
    return (value + 15) / 16 * 16;
}

// Finds the height of a frame with those of its deepest call. The checker refused recursion.
static uint64_t measure(Function *function) {
    Code *code = function->emitted;
    if (code->placed) {
        return code->height;
    }
    uint64_t deepest = 0;
    for (const CallEdge *edge = function->calls; edge != nullptr; edge = edge->next) {
        const uint64_t height = measure(edge->target);
        deepest = height > deepest ? height : deepest;
    }
    const uint64_t height = aligned(code->frame_size) + deepest;
    code->height = height > MAX_MEMORY ? MAX_MEMORY : (uint32_t)height;
    code->placed = true;
    return code->height;
}

// A frame ends where those of its deepest call begin, so no two that are active at once overlap.
static void place_frames(Writer *to) {
    for (uint32_t i = 0; i < to->out->function_count; i++) {
        const uint64_t height = measure(to->out->functions[i]);
        to->stack_bytes = height > to->stack_bytes ? (uint32_t)height : to->stack_bytes;
    }
    for (uint32_t i = 0; i < to->out->function_count; i++) {
        Code *code = to->out->functions[i]->emitted;
        code->frame_at = to->stack_bytes - code->height;
    }
}

static uint32_t type_number(Writer *to, const WasmSignature *type) {
    for (uint32_t i = 0; i < to->type_count; i++) {
        if (wasm_signature_equal(&to->types[i], type)) {
            return i;
        }
    }
    to->types[to->type_count] = *type;
    return to->type_count++;
}

static WasmSignature import_type(const Writer *to, const HostFunction *function) {
    return signature_of(to->arena, false, function->params, function->param_count, function->result);
}

static void add_section(Bytes *file, unsigned id, const Bytes *section) {
    bytes_byte(file, id);
    bytes_unsigned(file, section->size);
    bytes_add(file, section->at, section->size);
}

static void add_custom(Bytes *file, const char *name, const Bytes *content) {
    Bytes section = {.arena = file->arena};
    bytes_text(&section, text_of(name));
    bytes_add(&section, content->at, content->size);
    add_section(file, 0, &section);
}

static uint64_t resolve(const Writer *to, const Code *code, const Op *op) {
    switch (op->ref) {
    case REF_HELPER:
        return to->out->import_count + op->value;
    case REF_FUNCTION:
        return (uint64_t)to->out->import_count + to->out->helper_count + op->value;
    case REF_FRAME:
        return (uint64_t)to->stack_at + code->frame_at + op->value;
    case REF_DATA:
        return to->data_at + op->value;
    default: // REF_NONE, and REF_IMPORT since imports come first
        return op->value;
    }
}

static void write_op(const Writer *to, Bytes *body, const Code *code, const Op *op) {
    const uint64_t value = resolve(to, code, op);
    if (op->op >= 0x100) {
        bytes_byte(body, 0xFC);
        bytes_unsigned(body, op->op - 0x100);
    } else {
        bytes_byte(body, op->op);
    }
    switch (op->op) {
    case OP_BLOCK:
    case OP_LOOP:
    case OP_IF:
        bytes_byte(body, (unsigned)value);
        return;
    case OP_BR:
    case OP_BR_IF:
    case OP_CALL:
    case OP_LOCAL_GET:
    case OP_LOCAL_SET:
    case OP_LOCAL_TEE:
    case OP_GLOBAL_GET:
    case OP_GLOBAL_SET:
        bytes_unsigned(body, value);
        return;
    case OP_I32_CONST:
        bytes_signed(body, (int32_t)(uint32_t)value);
        return;
    case OP_I64_CONST:
        bytes_signed(body, (int64_t)value);
        return;
    case OP_F32_CONST:
        bytes_fixed(body, value, 4);
        return;
    case OP_F64_CONST:
        bytes_fixed(body, value, 8);
        return;
    case OP_MEMORY_COPY:
        bytes_fixed(body, 0, 2);
        return;
    case OP_MEMORY_FILL:
        bytes_fixed(body, 0, 1);
        return;
    default:
        break;
    }
    if (op->op >= OP_I32_LOAD && op->op <= OP_I64_STORE32) {
        const uint32_t size = access_bytes(op->op);
        unsigned align = 0;
        while (1U << align < size) {
            align++;
        }
        bytes_unsigned(body, align);
        bytes_unsigned(body, value);
    }
}

static void add_line(Writer *to, uint32_t offset, uint32_t line) {
    if (to->line_count == to->line_room) {
        const size_t room = 2 * to->line_room + 64;
        LineEntry *grown = arena_take(to->arena, room, sizeof *grown);
        for (size_t i = 0; i < to->line_count; i++) {
            grown[i] = to->lines[i];
        }
        to->lines = grown;
        to->line_room = room;
    }
    to->lines[to->line_count++] = (LineEntry){offset, line};
}

static void write_locals(Bytes *body, const Code *code) {
    uint32_t groups = 0;
    for (uint32_t i = 0; i < code->local_count; i++) {
        groups += i == 0 || code->locals[i] != code->locals[i - 1];
    }
    bytes_unsigned(body, groups);
    for (uint32_t i = 0; i < code->local_count;) {
        uint32_t end = i;
        while (end < code->local_count && code->locals[end] == code->locals[i]) {
            end++;
        }
        bytes_unsigned(body, end - i);
        bytes_byte(body, code->locals[i]);
        i = end;
    }
}

// Writes one body. The lines keep offsets from the start of the section until its place is known.
static void write_body(Writer *to, Bytes *section, const Code *code) {
    Bytes body = {.arena = to->arena};
    const size_t first = to->line_count;
    const Op burn = {.op = OP_CALL, .ref = REF_HELPER, .value = get_helper(to->out, HELPER_BURN, 0, nullptr)};
    uint32_t line = 0;
    write_locals(&body, code);
    for (size_t i = 0; i < code->count; i++) {
        const Op *op = &code->ops[i];
        if (op->op == OP_BURN && op->value == 0) {
            continue;
        }
        if (op->line != line) {
            line = op->line;
            add_line(to, (uint32_t)body.size, line);
        }
        if (op->op == OP_BURN) {
            const Op cost = {.op = OP_I64_CONST, .value = op->value};
            write_op(to, &body, code, &cost);
            write_op(to, &body, code, &burn);
        } else {
            write_op(to, &body, code, op);
        }
    }
    bytes_byte(&body, OP_END);
    bytes_unsigned(section, body.size);
    for (size_t i = first; i < to->line_count; i++) {
        to->lines[i].offset += (uint32_t)section->size;
    }
    bytes_add(section, body.at, body.size);
}

static void write_types(Writer *to, Bytes *file, Bytes *imports, Bytes *functions) {
    const Output *out = to->out;
    to->types =
        arena_take(to->arena, (size_t)out->import_count + out->helper_count + out->function_count, sizeof *to->types);
    bytes_unsigned(imports, out->import_count);
    for (uint32_t i = 0; i < out->import_count; i++) {
        const WasmSignature type = import_type(to, out->imports[i]);
        bytes_text(imports, out->imports[i]->module->versioned);
        bytes_text(imports, out->imports[i]->name);
        bytes_byte(imports, 0);
        bytes_unsigned(imports, type_number(to, &type));
    }
    bytes_unsigned(functions, (uint64_t)out->helper_count + out->function_count);
    for (uint32_t i = 0; i < out->helper_count; i++) {
        bytes_unsigned(functions, type_number(to, &out->helpers[i]->code.type));
    }
    for (uint32_t i = 0; i < out->function_count; i++) {
        const Code *code = out->functions[i]->emitted;
        bytes_unsigned(functions, type_number(to, &code->type));
    }
    Bytes types = {.arena = to->arena};
    bytes_unsigned(&types, to->type_count);
    for (uint32_t i = 0; i < to->type_count; i++) {
        bytes_byte(&types, 0x60);
        bytes_unsigned(&types, to->types[i].count);
        for (uint32_t j = 0; j < to->types[i].count; j++) {
            bytes_byte(&types, to->types[i].params[j]);
        }
        bytes_unsigned(&types, to->types[i].result != WASM_NONE);
        if (to->types[i].result != WASM_NONE) {
            bytes_byte(&types, to->types[i].result);
        }
    }
    add_section(file, 1, &types);
}

static void write_exports(const Writer *to, Bytes *file, const Layout *layout) {
    Bytes list = {.arena = to->arena};
    uint32_t count = 3;
    bytes_text(&list, text_of("memory"));
    bytes_fixed(&list, 0x0002, 2);
    bytes_text(&list, text_of("moa.fuel"));
    bytes_fixed(&list, 0x0003, 2);
    bytes_text(&list, text_of("moa.fault"));
    bytes_fixed(&list, 0x0103, 2);
    const EntityDecl *entity = to->out->program->file.entities;
    for (uint32_t i = 0; i < layout->entity_count; i++, entity = entity->next) {
        uint32_t migrations = 0;
        for (const Function *function = entity->functions; function != nullptr; function = function->next) {
            const int size = (int)entity->name.size;
            Text name = {};
            if (function->kind == FUNCTION_HANDLER) {
                name = text_format(to->arena, "%.*s.on_%.*s", size, entity->name.at, (int)function->name.size,
                                   function->name.at);
            } else if (function->kind == FUNCTION_MIGRATE) {
                name = text_format(to->arena, "%.*s.migrate_%u", size, entity->name.at, migrations++);
            } else {
                continue;
            }
            const Code *code = function->emitted;
            bytes_text(&list, name);
            bytes_byte(&list, 0);
            bytes_unsigned(&list, (uint64_t)to->out->import_count + to->out->helper_count + code->number);
            count++;
        }
    }
    Bytes section = {.arena = to->arena};
    bytes_unsigned(&section, count);
    bytes_add(&section, list.at, list.size);
    add_section(file, 7, &section);
}

static LayoutEntity describe_entity(const Writer *to, const EntityDecl *entity) {
    uint32_t count = 0;
    for (const Function *function = entity->functions; function != nullptr; function = function->next) {
        count++;
    }
    LayoutHandler *handlers = arena_take(to->arena, count, sizeof *handlers);
    LayoutMigration *migrations = arena_take(to->arena, count, sizeof *migrations);
    uint8_t *initial = arena_take(to->arena, entity->size, 1);
    LayoutEntity out = {.name = entity->name,
                        .fields = entity->layout,
                        .field_count = entity->field_count,
                        .size = entity->size,
                        .initial = initial,
                        .handlers = handlers,
                        .migrations = migrations};
    uint32_t next = 0;
    for (const StateField *field = entity->fields; field != nullptr; field = field->next) {
        Value value = {};
        if (constant_value(to->arena, field->value, &value)) {
            value_write(&value, initial + entity->layout[next].offset);
        }
        next++;
    }
    for (const Function *function = entity->functions; function != nullptr; function = function->next) {
        if (function->kind == FUNCTION_HANDLER) {
            handlers[out.handler_count++] = (LayoutHandler){function->event->module->versioned, function->event->name};
        } else if (function->kind == FUNCTION_MIGRATE) {
            uint32_t params = 0;
            for (const Param *param = function->params; param != nullptr; param = param->next) {
                params++;
            }
            TypeField *fields = arena_take(to->arena, params, sizeof *fields);
            params = 0;
            for (const Param *param = function->params; param != nullptr; param = param->next) {
                fields[params++] = (TypeField){.name = param->name, .type = param->local.type};
            }
            LayoutMigration *block = &migrations[out.migration_count++];
            *block = (LayoutMigration){.params = fields, .count = params};
            block->assigned = assigned_fields(to->arena, function, &block->assigned_count);
        }
    }
    return out;
}

// Gives the layout and the bytes that the arguments of the largest migrate block take.
static bool describe(const Writer *to, Layout *out, uint32_t *migration_bytes) {
    const Program *program = to->out->program;
    uint32_t count = 0;
    for (const EntityDecl *entity = program->file.entities; entity != nullptr; entity = entity->next) {
        count++;
    }
    LayoutEntity *entities = arena_take(to->arena, count, sizeof *entities);
    *out = (Layout){.record_at = RECORD_AT,
                    .types = program->types,
                    .type_count = program->type_count,
                    .entities = entities,
                    .entity_count = count};
    uint32_t next = 0;
    for (const EntityDecl *entity = program->file.entities; entity != nullptr; entity = entity->next) {
        entities[next] = describe_entity(to, entity);
        for (uint32_t i = 0; i < entities[next].migration_count; i++) {
            uint32_t align = 0;
            // The blocks came from describe_entity, which made them for this module alone.
            LayoutMigration *block = (LayoutMigration *)&entities[next].migrations[i];
            if (!type_lay_fields((TypeField *)block->params, block->count, &block->size, &align)) {
                return false;
            }
            *migration_bytes = block->size > *migration_bytes ? block->size : *migration_bytes;
        }
        next++;
    }
    return true;
}

static void write_memory(const Writer *to, Bytes *file, uint32_t pages) {
    Bytes memory = {.arena = to->arena};
    bytes_fixed(&memory, 0x0101, 2);
    bytes_unsigned(&memory, pages);
    bytes_unsigned(&memory, pages);
    add_section(file, 5, &memory);
    // moa.fuel is a mutable i64 and moa.fault a mutable i32. Both start at 0.
    static const uint8_t GLOBALS[] = {2, WASM_I64, 1, OP_I64_CONST, 0, OP_END, WASM_I32, 1, OP_I32_CONST, 0, OP_END};
    Bytes globals = {.arena = to->arena};
    bytes_add(&globals, GLOBALS, sizeof GLOBALS);
    add_section(file, 6, &globals);
}

static void write_code(Writer *to, Bytes *file) {
    const Output *out = to->out;
    Bytes section = {.arena = to->arena};
    bytes_unsigned(&section, (uint64_t)out->helper_count + out->function_count);
    for (uint32_t i = 0; i < out->helper_count; i++) {
        write_body(to, &section, &out->helpers[i]->code);
    }
    for (uint32_t i = 0; i < out->function_count; i++) {
        write_body(to, &section, out->functions[i]->emitted);
    }
    add_section(file, 10, &section);
    const uint32_t start = (uint32_t)(file->size - section.size);
    for (size_t i = 0; i < to->line_count; i++) {
        to->lines[i].offset += start;
    }
}

bool write_module(Output *out, Text *wasm) {
    static const uint8_t HEADER[] = {0, 'a', 's', 'm', 1, 0, 0, 0};
    Writer to = {.out = out, .arena = out->arena};
    // Every function charges fuel. The helper must have its number before the first call is written.
    (void)get_helper(out, HELPER_BURN, 0, nullptr);
    place_frames(&to);
    Layout layout = {};
    uint32_t migration_bytes = 0;
    const bool described = describe(&to, &layout, &migration_bytes);
    uint32_t state = 0;
    for (uint32_t i = 0; i < layout.entity_count; i++) {
        state = layout.entities[i].size > state ? layout.entities[i].size : state;
    }
    const uint64_t data_at = aligned((uint64_t)RECORD_AT + state);
    const uint64_t stack_at = aligned(data_at + out->data.size);
    // The host puts the arguments of a migrate block behind the stack.
    const uint64_t end = stack_at + to.stack_bytes + migration_bytes;
    if (!described || end > MAX_MEMORY) {
        return report(&out->program->report, NO_TYPE, (Range){0, 0, 1}, "the file needs more than 256 MiB of memory");
    }
    to.data_at = (uint32_t)data_at;
    to.stack_at = (uint32_t)stack_at;
    layout.stack_at = to.stack_at;
    layout.stack_bytes = to.stack_bytes;

    Bytes file = {.arena = out->arena};
    Bytes imports = {.arena = out->arena};
    Bytes functions = {.arena = out->arena};
    bytes_add(&file, HEADER, sizeof HEADER);
    write_types(&to, &file, &imports, &functions);
    add_section(&file, 2, &imports);
    add_section(&file, 3, &functions);
    write_memory(&to, &file, (uint32_t)((end + WASM_PAGE_BYTES - 1) / WASM_PAGE_BYTES));
    write_exports(&to, &file, &layout);
    write_code(&to, &file);
    if (out->data.size > 0) {
        Bytes data = {.arena = out->arena};
        bytes_unsigned(&data, 1);
        bytes_byte(&data, 0);
        bytes_byte(&data, OP_I32_CONST);
        bytes_signed(&data, to.data_at);
        bytes_byte(&data, OP_END);
        bytes_text(&data, (Text){(const char *)out->data.at, out->data.size});
        add_section(&file, 11, &data);
    }
    Bytes content = {.arena = out->arena};
    layout_write(&content, &layout);
    add_custom(&file, "moa.layout", &content);
    content = (Bytes){.arena = out->arena};
    imports_write(&content, &layout, out->imports, out->import_count);
    add_custom(&file, "moa.imports", &content);
    content = (Bytes){.arena = out->arena};
    lines_write(&content, to.lines, to.line_count);
    add_custom(&file, "moa.lines", &content);
    *wasm = (Text){(const char *)file.at, file.size};
    return true;
}
