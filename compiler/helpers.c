// Small functions that a module holds when its code needs them.
#include "emit.h"

#include "numbers.h"

#include <string.h>

void add_op(Arena *arena, Code *code, unsigned op, RefKind ref, uint64_t value, uint32_t line) {
    if (code->count == code->room) {
        const size_t room = 2 * code->room + 64;
        Op *grown = arena_take(arena, room, sizeof *grown);
        if (code->count > 0) {
            memcpy(grown, code->ops, code->count * sizeof *grown);
        }
        code->ops = grown;
        code->room = room;
    }
    code->ops[code->count++] = (Op){op, ref, line, value};
}

uint32_t add_local(Arena *arena, Code *code, WasmType type) {
    if (code->local_count == code->local_room) {
        const uint32_t room = 2 * code->local_room + 16;
        WasmType *grown = arena_take(arena, room, sizeof *grown);
        if (code->local_count > 0) {
            memcpy(grown, code->locals, code->local_count * sizeof *grown);
        }
        code->locals = grown;
        code->local_room = room;
    }
    code->locals[code->local_count] = type;
    return code->type.count + code->local_count++;
}

unsigned load_op(const Type *type) {
    switch (type_storage(type)->kind) {
    case TYPE_BOOL:
    case TYPE_U8:
        return OP_I32_LOAD8_U;
    case TYPE_I8:
        return OP_I32_LOAD8_S;
    case TYPE_U16:
        return OP_I32_LOAD16_U;
    case TYPE_I16:
        return OP_I32_LOAD16_S;
    case TYPE_F32:
        return OP_F32_LOAD;
    case TYPE_F64:
        return OP_F64_LOAD;
    case TYPE_I32:
    case TYPE_U32:
        return OP_I32_LOAD;
    default:
        return OP_I64_LOAD;
    }
}

unsigned store_op(const Type *type) {
    switch (type_storage(type)->kind) {
    case TYPE_BOOL:
    case TYPE_U8:
    case TYPE_I8:
        return OP_I32_STORE8;
    case TYPE_U16:
    case TYPE_I16:
        return OP_I32_STORE16;
    case TYPE_F32:
        return OP_F32_STORE;
    case TYPE_F64:
        return OP_F64_STORE;
    case TYPE_I32:
    case TYPE_U32:
        return OP_I32_STORE;
    default:
        return OP_I64_STORE;
    }
}

unsigned equal_op(const Type *type) {
    switch (type_wasm(type)) {
    case WASM_I64:
        return OP_I64_EQ;
    case WASM_F32:
        return OP_F32_EQ;
    case WASM_F64:
        return OP_F64_EQ;
    default:
        return OP_I32_EQ;
    }
}

typedef struct {
    Output *out;
    Code *code;
} Builder;

static void put(const Builder *to, unsigned op, uint64_t value) {
    add_op(to->out->arena, to->code, op, REF_NONE, value, 0);
}

// Faults when the condition on the stack holds.
static void fault_if(const Builder *to, FaultCode fault) {
    put(to, OP_IF, WASM_EMPTY);
    put(to, OP_I32_CONST, (uint64_t)fault);
    put(to, OP_GLOBAL_SET, GLOBAL_FAULT);
    put(to, OP_UNREACHABLE, 0);
    put(to, OP_END, 0);
}

static void build_burn(const Builder *to) {
    put(to, OP_GLOBAL_GET, GLOBAL_FUEL);
    put(to, OP_LOCAL_GET, 0);
    put(to, OP_I64_SUB, 0);
    put(to, OP_GLOBAL_SET, GLOBAL_FUEL);
    put(to, OP_GLOBAL_GET, GLOBAL_FUEL);
    put(to, OP_I64_CONST, 0);
    put(to, OP_I64_LT_S, 0);
    fault_if(to, FAULT_FUEL);
}

// Gives the index when it is under the count. A negative one is large without its sign.
static void build_index(const Builder *to, bool wide) {
    put(to, OP_LOCAL_GET, 0);
    put(to, OP_LOCAL_GET, 1);
    if (wide) {
        put(to, OP_I64_EXTEND_I32_U, 0);
    }
    put(to, wide ? OP_I64_GE_U : OP_I32_GE_U, 0);
    fault_if(to, FAULT_INDEX);
    put(to, OP_LOCAL_GET, 0);
    if (wide) {
        put(to, OP_I32_WRAP_I64, 0);
    }
}

// Divides after its checks. The third parameter of a signed division is the smallest value.
static void build_divide(const Builder *to, unsigned op) {
    const bool wide = op >= OP_I64_DIV_S;
    put(to, OP_LOCAL_GET, 1);
    put(to, wide ? OP_I64_EQZ : OP_I32_EQZ, 0);
    fault_if(to, FAULT_DIVISION);
    if (op == OP_I32_DIV_S || op == OP_I64_DIV_S) {
        const unsigned equal = wide ? OP_I64_EQ : OP_I32_EQ;
        put(to, OP_LOCAL_GET, 1);
        put(to, wide ? OP_I64_CONST : OP_I32_CONST, UINT64_MAX);
        put(to, equal, 0);
        put(to, OP_LOCAL_GET, 0);
        put(to, OP_LOCAL_GET, 2);
        put(to, equal, 0);
        put(to, OP_I32_AND, 0);
        fault_if(to, FAULT_DIVISION);
    }
    put(to, OP_LOCAL_GET, 0);
    put(to, OP_LOCAL_GET, 1);
    put(to, op, 0);
}

static void build_canonical(const Builder *to, bool wide) {
    put(to, OP_LOCAL_GET, 0);
    if (wide) {
        put(to, OP_F64_CONST, f64_bits(canonical_f64(__builtin_nan(""))));
    } else {
        put(to, OP_F32_CONST, f32_bits(canonical_f32(__builtin_nanf(""))));
    }
    put(to, OP_LOCAL_GET, 0);
    put(to, OP_LOCAL_GET, 0);
    put(to, wide ? OP_F64_EQ : OP_F32_EQ, 0);
    put(to, OP_SELECT, 0);
}

// Leaves the function with false when the parts at an offset differ.
static void compare_part(const Builder *to, const Type *type, uint32_t offset) {
    if (type_is_compound(type)) {
        for (unsigned side = 0; side < 2; side++) {
            put(to, OP_LOCAL_GET, side);
            put(to, OP_I32_CONST, offset);
            put(to, OP_I32_ADD, 0);
        }
        add_op(to->out->arena, to->code, OP_CALL, REF_HELPER, get_helper(to->out, HELPER_EQUAL, 0, type), 0);
    } else {
        put(to, OP_LOCAL_GET, 0);
        put(to, load_op(type), offset);
        put(to, OP_LOCAL_GET, 1);
        put(to, load_op(type), offset);
        put(to, equal_op(type), 0);
    }
    put(to, OP_I32_EQZ, 0);
    put(to, OP_IF, WASM_EMPTY);
    put(to, OP_I32_CONST, 0);
    put(to, OP_RETURN, 0);
    put(to, OP_END, 0);
}

static void build_equal(const Builder *to, const Type *type) {
    if (type->kind == TYPE_STRUCT) {
        for (uint32_t i = 0; i < type->count; i++) {
            compare_part(to, type->fields[i].type, type->fields[i].offset);
        }
        put(to, OP_I32_CONST, 1);
        return;
    }
    const uint32_t done = add_local(to->out->arena, to->code, WASM_I32);
    put(to, OP_LOOP, WASM_EMPTY);
    compare_part(to, type->element, 0);
    for (unsigned side = 0; side < 2; side++) {
        put(to, OP_LOCAL_GET, side);
        put(to, OP_I32_CONST, type->element->size);
        put(to, OP_I32_ADD, 0);
        put(to, OP_LOCAL_SET, side);
    }
    put(to, OP_LOCAL_GET, done);
    put(to, OP_I32_CONST, 1);
    put(to, OP_I32_ADD, 0);
    put(to, OP_LOCAL_TEE, done);
    put(to, OP_I32_CONST, type->count);
    put(to, OP_I32_LT_U, 0);
    put(to, OP_BR_IF, 0);
    put(to, OP_END, 0);
    put(to, OP_I32_CONST, 1);
}

static WasmSignature helper_type(HelperKind kind, unsigned op) {
    static const WasmType I32[] = {WASM_I32, WASM_I32, WASM_I32};
    static const WasmType I64[] = {WASM_I64, WASM_I64, WASM_I64};
    static const WasmType WIDE_INDEX[] = {WASM_I64, WASM_I32};
    static const WasmType F32[] = {WASM_F32};
    static const WasmType F64[] = {WASM_F64};
    switch (kind) {
    case HELPER_BURN:
        return (WasmSignature){I64, 1, WASM_NONE};
    case HELPER_INDEX64:
        return (WasmSignature){WIDE_INDEX, 2, WASM_I32};
    case HELPER_DIVIDE: {
        const uint32_t count = op == OP_I32_DIV_S || op == OP_I64_DIV_S ? 3 : 2;
        return op >= OP_I64_DIV_S ? (WasmSignature){I64, count, WASM_I64} : (WasmSignature){I32, count, WASM_I32};
    }
    case HELPER_NAN32:
        return (WasmSignature){F32, 1, WASM_F32};
    case HELPER_NAN64:
        return (WasmSignature){F64, 1, WASM_F64};
    default: // HELPER_INDEX32 and HELPER_EQUAL
        return (WasmSignature){I32, 2, WASM_I32};
    }
}

uint32_t get_helper(Output *out, HelperKind kind, unsigned op, const Type *type) {
    for (uint32_t i = 0; i < out->helper_count; i++) {
        if (out->helpers[i]->kind == kind && out->helpers[i]->op == op && out->helpers[i]->type == type) {
            return i;
        }
    }
    if (out->helper_count == out->helper_room) {
        const uint32_t room = 2 * out->helper_room + 16;
        Helper **grown = (Helper **)arena_take(out->arena, room, sizeof *grown);
        if (out->helper_count > 0) {
            memcpy((void *)grown, (const void *)out->helpers, out->helper_count * sizeof *grown);
        }
        out->helpers = grown;
        out->helper_room = room;
    }
    Helper *helper = arena_take(out->arena, 1, sizeof *helper);
    *helper = (Helper){.kind = kind, .op = op, .type = type, .code = {.type = helper_type(kind, op)}};
    const uint32_t number = out->helper_count++;
    out->helpers[number] = helper;
    const Builder to = {out, &helper->code};
    switch (kind) {
    case HELPER_BURN:
        build_burn(&to);
        break;
    case HELPER_INDEX32:
    case HELPER_INDEX64:
        build_index(&to, kind == HELPER_INDEX64);
        break;
    case HELPER_DIVIDE:
        build_divide(&to, op);
        break;
    case HELPER_NAN32:
    case HELPER_NAN64:
        build_canonical(&to, kind == HELPER_NAN64);
        break;
    case HELPER_EQUAL:
        build_equal(&to, type);
        break;
    }
    return number;
}
