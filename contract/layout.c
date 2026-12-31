// The custom sections moa.layout, moa.imports and moa.lines.
#include "module.h"

enum { LAYOUT_VERSION = 2, MAX_TYPE_DEPTH = 32, MAX_ENTITIES = 1024, BAD_MODULE = 5005 };

static void write_type(Bytes *out, const Layout *layout, const Type *type) {
    bytes_byte(out, (unsigned)type->kind);
    if (type->kind == TYPE_ARRAY) {
        bytes_unsigned(out, type->count);
        write_type(out, layout, type->element);
    } else if (type->kind == TYPE_ENUM || type->kind == TYPE_STRUCT) {
        uint32_t index = 0;
        while (index < layout->type_count && layout->types[index] != type) {
            index++;
        }
        bytes_unsigned(out, index);
    }
}

static void write_fields(Bytes *out, const Layout *layout, const TypeField *fields, uint32_t count) {
    bytes_unsigned(out, count);
    for (uint32_t i = 0; i < count; i++) {
        bytes_text(out, fields[i].name);
        write_type(out, layout, fields[i].type);
        bytes_unsigned(out, fields[i].offset);
    }
}

static void write_named_type(Bytes *out, const Layout *layout, const Type *type) {
    bytes_byte(out, (unsigned)type->kind);
    bytes_text(out, type->name);
    if (type->kind == TYPE_STRUCT) {
        write_fields(out, layout, type->fields, type->count);
        return;
    }
    bytes_byte(out, (unsigned)type->base->kind);
    bytes_unsigned(out, type->count);
    for (uint32_t i = 0; i < type->count; i++) {
        bytes_text(out, type->variants[i].name);
        bytes_signed(out, (int64_t)type->variants[i].value);
    }
}

void layout_write(Bytes *out, const Layout *layout) {
    bytes_byte(out, LAYOUT_VERSION);
    bytes_unsigned(out, layout->record_at);
    bytes_unsigned(out, layout->stack_at);
    bytes_unsigned(out, layout->stack_bytes);
    bytes_unsigned(out, layout->type_count);
    for (uint32_t i = 0; i < layout->type_count; i++) {
        write_named_type(out, layout, layout->types[i]);
    }
    bytes_unsigned(out, layout->entity_count);
    for (uint32_t i = 0; i < layout->entity_count; i++) {
        const LayoutEntity *entity = &layout->entities[i];
        bytes_text(out, entity->name);
        write_fields(out, layout, entity->fields, entity->field_count);
        bytes_text(out, (Text){(const char *)entity->initial, entity->size});
        bytes_unsigned(out, entity->handler_count);
        for (uint32_t j = 0; j < entity->handler_count; j++) {
            bytes_text(out, entity->handlers[j].module);
            bytes_text(out, entity->handlers[j].event);
        }
        bytes_unsigned(out, entity->migration_count);
        for (uint32_t j = 0; j < entity->migration_count; j++) {
            const LayoutMigration *block = &entity->migrations[j];
            write_fields(out, layout, block->params, block->count);
            bytes_unsigned(out, block->assigned_count);
            for (uint32_t k = 0; k < block->assigned_count; k++) {
                bytes_unsigned(out, block->assigned[k]);
            }
        }
    }
}

void imports_write(Bytes *out, const Layout *layout, const HostFunction *const *imports, uint32_t count) {
    bytes_unsigned(out, count);
    for (uint32_t i = 0; i < count; i++) {
        const HostFunction *function = imports[i];
        bytes_text(out, function->module->versioned);
        bytes_text(out, function->name);
        bytes_byte(out, function->is_command ? 1 : 0);
        bytes_unsigned(out, function->cost);
        bytes_unsigned(out, function->param_count);
        for (uint32_t j = 0; j < function->param_count; j++) {
            write_type(out, layout, function->params[j].type);
        }
        write_type(out, layout, function->result);
    }
}

void lines_write(Bytes *out, const LineEntry *lines, size_t count) {
    LineEntry last = {};
    bytes_unsigned(out, count);
    for (size_t i = 0; i < count; i++) {
        bytes_unsigned(out, lines[i].offset - last.offset);
        bytes_signed(out, (int64_t)lines[i].line - (int64_t)last.line);
        last = lines[i];
    }
}

typedef struct {
    Arena *arena;
    Reader in;
    Layout *layout;
    Problem *why;
} LayoutReader;

static bool fail(const LayoutReader *reader, const char *what) {
    return problem_set(reader->why, BAD_MODULE, "moa.layout: %s", what);
}

// Gives null for a type that is not valid here.
static const Type *read_type(LayoutReader *reader, unsigned depth) {
    const unsigned kind = read_byte(&reader->in);
    if (kind >= TYPE_BOOL && kind <= TYPE_ENTITY) {
        return type_scalar((TypeKind)kind);
    }
    const uint32_t number = read_u32(&reader->in);
    if (kind == TYPE_ENUM || kind == TYPE_STRUCT) {
        const bool known = number < reader->layout->type_count && reader->layout->types[number]->kind == kind;
        return known ? reader->layout->types[number] : nullptr;
    }
    if (kind != TYPE_ARRAY || depth == MAX_TYPE_DEPTH) {
        return nullptr;
    }
    const Type *element = read_type(reader, depth + 1);
    return element == nullptr ? nullptr : type_array(reader->arena, element, number);
}

// The offsets must be those of the layout rule, so nothing else checks them again.
static bool read_fields(LayoutReader *reader, const TypeField **out, uint32_t *count, uint32_t *size, uint32_t *align) {
    *count = read_count(&reader->in);
    TypeField *fields = arena_take(reader->arena, *count, sizeof *fields);
    uint32_t *offsets = arena_take(reader->arena, *count, sizeof *offsets);
    for (uint32_t i = 0; i < *count; i++) {
        fields[i].name = read_text(&reader->in);
        fields[i].type = read_type(reader, 0);
        offsets[i] = read_u32(&reader->in);
        if (reader->in.failed || fields[i].type == nullptr) {
            return fail(reader, "a field is malformed");
        }
    }
    if (!type_lay_fields(fields, *count, size, align)) {
        return fail(reader, "a type is too large");
    }
    for (uint32_t i = 0; i < *count; i++) {
        if (fields[i].offset != offsets[i]) {
            return fail(reader, "a field stands at a wrong offset");
        }
    }
    *out = fields;
    return true;
}

static bool read_named_type(LayoutReader *reader, Type *type) {
    const unsigned kind = read_byte(&reader->in);
    type->name = read_text(&reader->in);
    if (kind == TYPE_STRUCT) {
        type->kind = TYPE_STRUCT;
        return read_fields(reader, &type->fields, &type->count, &type->size, &type->align) &&
               (type->count > 0 || fail(reader, "a struct has no field"));
    }
    const unsigned base = read_byte(&reader->in);
    if (kind != TYPE_ENUM || base < TYPE_I8 || base > TYPE_U64) {
        return fail(reader, "a type is neither an enum nor a struct");
    }
    type->kind = TYPE_ENUM;
    type->base = type_scalar((TypeKind)base);
    type->size = type->base->size;
    type->align = type->base->align;
    type->count = read_count(&reader->in);
    TypeVariant *variants = arena_take(reader->arena, type->count, sizeof *variants);
    for (uint32_t i = 0; i < type->count; i++) {
        variants[i].name = read_text(&reader->in);
        variants[i].value = (uint64_t)read_signed(&reader->in, 64);
    }
    type->variants = variants;
    return !reader->in.failed || fail(reader, "an enum is malformed");
}

static bool read_migration(LayoutReader *reader, uint32_t field_count, LayoutMigration *block) {
    uint32_t align = 1;
    if (!read_fields(reader, &block->params, &block->count, &block->size, &align)) {
        return false;
    }
    block->assigned_count = read_count(&reader->in);
    uint32_t *assigned = arena_take(reader->arena, block->assigned_count, sizeof *assigned);
    bool valid = block->count > 0;
    for (uint32_t i = 0; i < block->assigned_count; i++) {
        assigned[i] = read_u32(&reader->in);
        valid = valid && assigned[i] < field_count && (i == 0 || assigned[i] > assigned[i - 1]);
    }
    block->assigned = assigned;
    return (valid && !reader->in.failed) || fail(reader, "a migrate block is malformed");
}

static bool read_entity(LayoutReader *reader, LayoutEntity *entity) {
    uint32_t align = 1;
    entity->name = read_text(&reader->in);
    if (!read_fields(reader, &entity->fields, &entity->field_count, &entity->size, &align)) {
        return false;
    }
    const Text initial = read_text(&reader->in);
    if (reader->in.failed || initial.size != entity->size) {
        return fail(reader, "a new state has a wrong size");
    }
    entity->initial = (const uint8_t *)initial.at;
    entity->handler_count = read_count(&reader->in);
    LayoutHandler *handlers = arena_take(reader->arena, entity->handler_count, sizeof *handlers);
    for (uint32_t i = 0; i < entity->handler_count; i++) {
        handlers[i].module = read_text(&reader->in);
        handlers[i].event = read_text(&reader->in);
    }
    entity->handlers = handlers;
    entity->migration_count = read_count(&reader->in);
    LayoutMigration *migrations = arena_take(reader->arena, entity->migration_count, sizeof *migrations);
    entity->migrations = migrations;
    for (uint32_t i = 0; i < entity->migration_count; i++) {
        if (!read_migration(reader, entity->field_count, &migrations[i])) {
            return false;
        }
    }
    return !reader->in.failed || fail(reader, "an entity is malformed");
}

bool layout_read(Arena *arena, Reader in, Layout *out, Problem *why) {
    *out = (Layout){};
    LayoutReader reader = {.arena = arena, .in = in, .layout = out, .why = why};
    if (read_byte(&reader.in) != LAYOUT_VERSION) {
        return fail(&reader, "the version is unknown");
    }
    out->record_at = read_u32(&reader.in);
    out->stack_at = read_u32(&reader.in);
    out->stack_bytes = read_u32(&reader.in);
    const uint32_t type_count = read_count(&reader.in);
    Type *types = arena_take(arena, type_count, sizeof *types);
    const Type **pointers = (const Type **)arena_take(arena, type_count, sizeof *pointers);
    out->types = pointers;
    for (uint32_t i = 0; i < type_count; i++) {
        if (!read_named_type(&reader, &types[i])) {
            return false;
        }
        pointers[i] = &types[i];
        out->type_count++; // a type can use those before it alone
    }
    const uint32_t entity_count = read_count(&reader.in);
    if (entity_count > MAX_ENTITIES) {
        return fail(&reader, "it has more than 1024 entities");
    }
    LayoutEntity *entities = arena_take(arena, entity_count, sizeof *entities);
    out->entities = entities;
    for (uint32_t i = 0; i < entity_count; i++) {
        if (!read_entity(&reader, &entities[i])) {
            return false;
        }
        for (uint32_t j = 0; j < i; j++) {
            if (text_equal(entities[i].name, entities[j].name)) {
                return fail(&reader, "an entity stands twice");
            }
        }
        entities[i].first_migration = out->migration_count;
        out->migration_count += entities[i].migration_count;
        out->entity_count++;
    }
    return (!reader.in.failed && reader.in.at == reader.in.end) || fail(&reader, "bytes follow the last entity");
}
