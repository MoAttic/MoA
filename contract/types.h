// The types of MoA values and their place in memory, as docs/specification/MoaSemantics.md gives them.
#ifndef MOA_CONTRACT_TYPES_H
#define MOA_CONTRACT_TYPES_H

#include "text.h"

// The order stands in the moa.layout section and in runtime/include/moa.h.
typedef enum {
    TYPE_NONE,
    TYPE_BOOL,
    TYPE_I8,
    TYPE_I16,
    TYPE_I32,
    TYPE_I64,
    TYPE_U8,
    TYPE_U16,
    TYPE_U32,
    TYPE_U64,
    TYPE_F32,
    TYPE_F64,
    TYPE_ENTITY,
    TYPE_STR,
    TYPE_ENUM,
    TYPE_STRUCT,
    TYPE_ARRAY,
} TypeKind;

typedef struct Type Type;

typedef struct {
    Text name;
    const Type *type;
    uint32_t offset;
} TypeField;

typedef struct {
    Text name;
    uint64_t value; // extended to 64 bits by the sign of the integer type
} TypeVariant;

struct Type {
    TypeKind kind;
    uint32_t size;
    uint32_t align;
    Text name;
    const Type *base; // TYPE_ENUM
    const TypeVariant *variants;
    const TypeField *fields; // TYPE_STRUCT
    uint32_t count;          // variants, fields or elements
    const Type *element;     // TYPE_ARRAY
};

// The largest value of one type. It keeps every sum of sizes inside 32 bits.
enum { MAX_TYPE_BYTES = 16777216 };

[[nodiscard]] const Type *type_scalar(TypeKind kind);

// The number, bool, Entity or str of that name, or null.
[[nodiscard]] const Type *type_named(Text name);

[[nodiscard]] bool type_is_integer(const Type *type);
[[nodiscard]] bool type_is_signed(const Type *type); // an integer that has a sign
[[nodiscard]] bool type_is_float(const Type *type);
[[nodiscard]] bool type_is_number(const Type *type);
[[nodiscard]] bool type_is_compound(const Type *type); // a struct or an array

// The type itself, or the integer type of an enum.
[[nodiscard]] const Type *type_storage(const Type *type);

// True when a value of the type holds a value of the kind.
[[nodiscard]] bool type_holds(const Type *type, TypeKind kind);

// True when both types have the same shape. Names of enums and structs do not count.
[[nodiscard]] bool type_same_shape(const Type *a, const Type *b);

// Gives each field its offset and the whole its size and alignment. False when it is too large.
[[nodiscard]] bool type_lay_fields(TypeField *fields, size_t count, uint32_t *size, uint32_t *align);

[[nodiscard]] const Type *type_array(Arena *arena, const Type *element, uint32_t count);

// Text for a message, such as [f32; 4].
[[nodiscard]] Text type_text(Arena *arena, const Type *type);

// The WebAssembly type of a scalar value or of the address of a compound value.
typedef enum : uint8_t {
    WASM_NONE = 0,
    WASM_EMPTY = 0x40,
    WASM_F64 = 0x7C,
    WASM_F32 = 0x7D,
    WASM_I64 = 0x7E,
    WASM_I32 = 0x7F,
} WasmType;

[[nodiscard]] WasmType type_wasm(const Type *type);

typedef struct {
    const WasmType *params;
    uint32_t count;
    WasmType result;
} WasmSignature;

[[nodiscard]] bool wasm_signature_equal(const WasmSignature *a, const WasmSignature *b);

// A str takes an address and a size. A compound result is an address after the last parameter.
[[nodiscard]] WasmSignature signature_of(Arena *arena, bool has_self, const TypeField *params, size_t count,
                                         const Type *result);

#endif
