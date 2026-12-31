#include "values.h"

#include "numbers.h"

#include <stdlib.h>
#include <string.h>

static_assert((int)MOA_BOOL == (int)TYPE_BOOL && (int)MOA_U8 == (int)TYPE_U8 && (int)MOA_F32 == (int)TYPE_F32 &&
              (int)MOA_ENTITY == (int)TYPE_ENTITY && (int)MOA_STR == (int)TYPE_STR &&
              (int)MOA_ARRAY == (int)TYPE_ARRAY);
static_assert(sizeof(bool) == 1);

bool buffer_reserve(Buffer *buffer, size_t more) {
    if (buffer->room - buffer->size >= more) {
        return true;
    }
    const size_t room = 2 * buffer->room + more + 64;
    uint8_t *grown = realloc(buffer->at, room);
    if (grown == nullptr) {
        return false;
    }
    buffer->at = grown;
    buffer->room = room;
    return true;
}

void buffer_free(Buffer *buffer) {
    free(buffer->at);
    *buffer = (Buffer){};
}

static int64_t narrow_signed(TypeKind kind, uint64_t slot) {
    switch (kind) {
    case TYPE_I8:
        return (int8_t)slot;
    case TYPE_I16:
        return (int16_t)slot;
    case TYPE_I32:
        return (int32_t)slot;
    default:
        return (int64_t)slot;
    }
}

static uint64_t narrow_unsigned(TypeKind kind, uint64_t slot) {
    switch (kind) {
    case TYPE_U8:
        return (uint8_t)slot;
    case TYPE_U16:
        return (uint16_t)slot;
    case TYPE_U32:
        return (uint32_t)slot;
    default:
        return slot;
    }
}

MoaValue value_from_slot(const Type *type, uint64_t slot) {
    MoaValue value = {.kind = (MoaKind)type->kind};
    const Type *storage = type_storage(type);
    if (type_is_signed(storage)) {
        value.as.integer = narrow_signed(storage->kind, slot);
    } else if (storage->kind == TYPE_BOOL) {
        value.as.boolean = (uint32_t)slot != 0;
    } else if (storage->kind == TYPE_F32) {
        value.as.f32 = canonical_f32(f32_of_bits((uint32_t)slot));
    } else if (storage->kind == TYPE_F64) {
        value.as.f64 = canonical_f64(f64_of_bits(slot));
    } else if (storage->kind == TYPE_ENTITY) {
        value.as.entity = slot;
    } else {
        value.as.natural = narrow_unsigned(storage->kind, slot);
    }
    return value;
}

uint64_t value_to_slot(const Type *type, const MoaValue *value) {
    switch (type->kind) {
    case TYPE_BOOL:
        return value->as.boolean ? 1 : 0;
    case TYPE_I8:
    case TYPE_I16:
    case TYPE_I32:
        return (uint32_t)(int32_t)narrow_signed(type->kind, value->as.natural);
    case TYPE_F32:
        return f32_bits(canonical_f32(value->as.f32));
    case TYPE_F64:
        return f64_bits(canonical_f64(value->as.f64));
    case TYPE_ENTITY:
        return value->as.entity;
    default:
        return narrow_unsigned(type->kind, value->as.natural);
    }
}

MoaValue value_from_bytes(const Type *type, const uint8_t *bytes) {
    if (type_is_compound(type)) {
        return (MoaValue){.kind = (MoaKind)type->kind, .bytes = bytes, .size = type->size};
    }
    uint64_t slot = 0;
    memcpy(&slot, bytes, type->size);
    return value_from_slot(type, slot);
}

void settle_type(const Type *type, uint8_t *bytes) {
    if (type->kind == TYPE_STRUCT) {
        settle_fields(type->fields, type->count, type->size, bytes);
    } else if (type->kind == TYPE_ARRAY) {
        const TypeKind element = type_storage(type->element)->kind;
        const bool plain = type_is_integer(type_storage(type->element)) || element == TYPE_ENTITY;
        for (uint32_t i = 0; !plain && i < type->count; i++) {
            settle_type(type->element, bytes + (size_t)i * type->element->size);
        }
    } else if (type->kind == TYPE_BOOL) {
        *bytes = *bytes != 0;
    } else if (type_is_float(type)) {
        const MoaValue value = value_from_bytes(type, bytes);
        const uint64_t slot = value_to_slot(type, &value);
        memcpy(bytes, &slot, type->size);
    }
}

void settle_fields(const TypeField *fields, uint32_t count, uint32_t size, uint8_t *bytes) {
    uint32_t end = 0;
    for (uint32_t i = 0; i < count; i++) {
        memset(bytes + end, 0, fields[i].offset - end);
        settle_type(fields[i].type, bytes + fields[i].offset);
        end = fields[i].offset + fields[i].type->size;
    }
    if (size > end) {
        memset(bytes + end, 0, size - end);
    }
}
