#include "types.h"

static const struct {
    const char *name;
    Type type;
} SCALARS[] = {
    {"nothing", {.kind = TYPE_NONE}},
    {"bool", {.kind = TYPE_BOOL, .size = 1, .align = 1}},
    {"i8", {.kind = TYPE_I8, .size = 1, .align = 1}},
    {"i16", {.kind = TYPE_I16, .size = 2, .align = 2}},
    {"i32", {.kind = TYPE_I32, .size = 4, .align = 4}},
    {"i64", {.kind = TYPE_I64, .size = 8, .align = 8}},
    {"u8", {.kind = TYPE_U8, .size = 1, .align = 1}},
    {"u16", {.kind = TYPE_U16, .size = 2, .align = 2}},
    {"u32", {.kind = TYPE_U32, .size = 4, .align = 4}},
    {"u64", {.kind = TYPE_U64, .size = 8, .align = 8}},
    {"f32", {.kind = TYPE_F32, .size = 4, .align = 4}},
    {"f64", {.kind = TYPE_F64, .size = 8, .align = 8}},
    {"Entity", {.kind = TYPE_ENTITY, .size = 8, .align = 8}},
    {"str", {.kind = TYPE_STR}},
};

const Type *type_scalar(TypeKind kind) {
    return &SCALARS[kind].type;
}

const Type *type_named(Text name) {
    for (size_t i = TYPE_BOOL; i < sizeof SCALARS / sizeof *SCALARS; i++) {
        if (text_is(name, SCALARS[i].name)) {
            return &SCALARS[i].type;
        }
    }
    return nullptr;
}

bool type_is_integer(const Type *type) {
    return type->kind >= TYPE_I8 && type->kind <= TYPE_U64;
}

bool type_is_signed(const Type *type) {
    return type->kind >= TYPE_I8 && type->kind <= TYPE_I64;
}

bool type_is_float(const Type *type) {
    return type->kind == TYPE_F32 || type->kind == TYPE_F64;
}

bool type_is_number(const Type *type) {
    return type_is_integer(type) || type_is_float(type);
}

bool type_is_compound(const Type *type) {
    return type->kind == TYPE_STRUCT || type->kind == TYPE_ARRAY;
}

const Type *type_storage(const Type *type) {
    return type->kind == TYPE_ENUM ? type->base : type;
}

bool type_holds(const Type *type, TypeKind kind) {
    if (type->kind == kind) {
        return true;
    }
    if (type->kind == TYPE_ARRAY) {
        return type_holds(type->element, kind);
    }
    for (uint32_t i = 0; type->kind == TYPE_STRUCT && i < type->count; i++) {
        if (type_holds(type->fields[i].type, kind)) {
            return true;
        }
    }
    return false;
}

bool type_same_shape(const Type *a, const Type *b) {
    if (a == b) {
        return true;
    }
    if (a->kind != b->kind || a->size != b->size || a->count != b->count) {
        return false;
    }
    if (a->kind == TYPE_ENUM) {
        return a->base == b->base;
    }
    if (a->kind == TYPE_ARRAY) {
        return type_same_shape(a->element, b->element);
    }
    for (uint32_t i = 0; a->kind == TYPE_STRUCT && i < a->count; i++) {
        if (!text_equal(a->fields[i].name, b->fields[i].name) ||
            !type_same_shape(a->fields[i].type, b->fields[i].type)) {
            return false;
        }
    }
    return true;
}

static uint64_t align_up(uint64_t value, uint32_t align) {
    return (value + align - 1) / align * align;
}

bool type_lay_fields(TypeField *fields, size_t count, uint32_t *size, uint32_t *align) {
    uint64_t end = 0;
    *align = 1;
    for (size_t i = 0; i < count; i++) {
        const Type *type = fields[i].type;
        end = align_up(end, type->align);
        fields[i].offset = (uint32_t)end;
        end += type->size;
        *align = type->align > *align ? type->align : *align;
        if (end > MAX_TYPE_BYTES) {
            return false;
        }
    }
    *size = (uint32_t)align_up(end, *align);
    return *size <= MAX_TYPE_BYTES;
}

const Type *type_array(Arena *arena, const Type *element, uint32_t count) {
    const uint64_t size = (uint64_t)element->size * count;
    if (count == 0 || size > MAX_TYPE_BYTES) {
        return nullptr;
    }
    Type *type = arena_take(arena, 1, sizeof *type);
    *type = (Type){
        .kind = TYPE_ARRAY, .size = (uint32_t)size, .align = element->align, .count = count, .element = element};
    return type;
}

Text type_text(Arena *arena, const Type *type) {
    if (type->kind == TYPE_ARRAY) {
        const Text element = type_text(arena, type->element);
        return text_format(arena, "[%.*s; %u]", (int)element.size, element.at, type->count);
    }
    return type->name.size > 0 ? type->name : text_of(SCALARS[type->kind].name);
}

WasmType type_wasm(const Type *type) {
    switch (type_storage(type)->kind) {
    case TYPE_NONE:
        return WASM_NONE;
    case TYPE_I64:
    case TYPE_U64:
    case TYPE_ENTITY:
        return WASM_I64;
    case TYPE_F32:
        return WASM_F32;
    case TYPE_F64:
        return WASM_F64;
    default:
        return WASM_I32;
    }
}

bool wasm_signature_equal(const WasmSignature *a, const WasmSignature *b) {
    bool equal = a->count == b->count && a->result == b->result;
    for (uint32_t i = 0; equal && i < a->count; i++) {
        equal = a->params[i] == b->params[i];
    }
    return equal;
}

WasmSignature signature_of(Arena *arena, bool has_self, const TypeField *params, size_t count, const Type *result) {
    WasmType *types = arena_take(arena, 2 * count + 2, sizeof *types);
    uint32_t used = 0;
    if (has_self) {
        types[used++] = WASM_I64;
    }
    for (size_t i = 0; i < count; i++) {
        types[used++] = type_wasm(params[i].type);
        if (params[i].type->kind == TYPE_STR) {
            types[used++] = WASM_I32;
        }
    }
    if (type_is_compound(result)) {
        types[used++] = WASM_I32;
    }
    return (WasmSignature){types, used, type_is_compound(result) ? WASM_NONE : type_wasm(result)};
}
