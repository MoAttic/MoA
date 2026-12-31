// Turns checked functions into WebAssembly instructions and counts their fuel.
//
// Fuel is charged for each straight run of code at its start. begin_run opens a run and charge adds
// to it. docs/specification/MoaSandbox.md says what costs what and where a run ends.
#include "emit.h"

#include <string.h>

typedef struct {
    Output *out;
    Arena *arena;
    Code *code;
    uint32_t line;
    size_t run;     // the OP_BURN of the current run
    uint32_t depth; // open blocks
    uint32_t break_to;
    uint32_t continue_to;
} Emitter;

// Where a value stands. The offset is added to the place.
typedef enum {
    AT_RECORD, // the state of the entity
    AT_FRAME,
    AT_DATA,
    AT_LOCAL, // a WebAssembly local holds the address
} BaseKind;

typedef struct {
    BaseKind base;
    uint32_t place;
    uint32_t offset;
} Address;

enum { FUEL_BLOCK = 64, LARGEST_REPEAT = 4096 };

static void emit_scalar(Emitter *to, const Expr *expr);
static Address emit_address(Emitter *to, const Expr *expr);
static void emit_into(Emitter *to, const Expr *expr, Address place);
static void emit_block(Emitter *to, const Block *block);
static void emit_statement(Emitter *to, Statement *statement);

static void put(const Emitter *to, unsigned op, uint64_t value) {
    add_op(to->arena, to->code, op, REF_NONE, value, to->line);
}

static void put_ref(const Emitter *to, unsigned op, RefKind ref, uint64_t value) {
    add_op(to->arena, to->code, op, ref, value, to->line);
}

static void call_helper(const Emitter *to, HelperKind kind, unsigned op, const Type *type) {
    put_ref(to, OP_CALL, REF_HELPER, get_helper(to->out, kind, op, type));
}

static void begin_run(Emitter *to) {
    to->run = to->code->count;
    put(to, OP_BURN, 0);
}

static void charge(const Emitter *to, uint64_t cost) {
    to->code->ops[to->run].value += cost;
}

// A copy, a comparison or a fill of a struct or an array.
static void charge_bytes(const Emitter *to, const Type *type) {
    if (type_is_compound(type)) {
        charge(to, (type->size + FUEL_BLOCK - 1) / FUEL_BLOCK);
    }
}

static void open_block(Emitter *to, unsigned op, WasmType result) {
    put(to, op, result);
    to->depth++;
}

static void close_block(Emitter *to) {
    put(to, OP_END, 0);
    to->depth--;
}

static uint32_t take_frame(const Emitter *to, const Type *type) {
    const uint32_t at = (to->code->frame_size + type->align - 1) / type->align * type->align;
    to->code->frame_size = at + type->size;
    return at;
}

static Address moved(Address address, uint32_t offset) {
    address.offset += offset;
    return address;
}

// Puts the address without its offset, which an access adds itself.
static void push_base(const Emitter *to, Address address) {
    switch (address.base) {
    case AT_RECORD:
        put(to, OP_I32_CONST, RECORD_AT);
        break;
    case AT_FRAME:
        put_ref(to, OP_I32_CONST, REF_FRAME, address.place);
        break;
    case AT_DATA:
        put_ref(to, OP_I32_CONST, REF_DATA, address.place);
        break;
    case AT_LOCAL:
        put(to, OP_LOCAL_GET, address.place);
        break;
    }
}

static void push_address(const Emitter *to, Address address) {
    push_base(to, address);
    if (address.offset > 0) {
        put(to, OP_I32_CONST, address.offset);
        put(to, OP_I32_ADD, 0);
    }
}

static void copy(const Emitter *to, Address place, Address from, uint32_t size) {
    push_address(to, place);
    push_address(to, from);
    put(to, OP_I32_CONST, size);
    put(to, OP_MEMORY_COPY, 0);
}

static void clear(const Emitter *to, Address place, uint32_t size) {
    push_address(to, place);
    put(to, OP_I32_CONST, 0);
    put(to, OP_I32_CONST, size);
    put(to, OP_MEMORY_FILL, 0);
}

static uint32_t add_data(Output *out, Text bytes) {
    for (size_t i = 0; i < out->piece_count; i++) {
        if (text_equal(out->pieces[i].bytes, bytes)) {
            return out->pieces[i].at;
        }
    }
    if (out->piece_count == out->piece_room) {
        const size_t room = 2 * out->piece_room + 16;
        DataPiece *grown = arena_take(out->arena, room, sizeof *grown);
        if (out->piece_count > 0) {
            memcpy(grown, out->pieces, out->piece_count * sizeof *grown);
        }
        out->pieces = grown;
        out->piece_room = room;
    }
    while (out->data.size % 8 != 0) {
        bytes_byte(&out->data, 0);
    }
    const uint32_t at = (uint32_t)out->data.size;
    bytes_add(&out->data, bytes.at, bytes.size);
    out->pieces[out->piece_count++] = (DataPiece){at, bytes};
    return at;
}

static Address data_address(const Emitter *to, Text bytes) {
    return (Address){.base = AT_DATA, .place = add_data(to->out, bytes)};
}

static void push_constant(const Emitter *to, const Type *type, uint64_t bits) {
    switch (type_wasm(type)) {
    case WASM_I64:
        put(to, OP_I64_CONST, bits);
        break;
    case WASM_F32:
        put(to, OP_F32_CONST, bits);
        break;
    case WASM_F64:
        put(to, OP_F64_CONST, bits);
        break;
    default:
        put(to, OP_I32_CONST, bits);
        break;
    }
}

static Text bytes_of(const Emitter *to, const Value *value) {
    uint8_t *bytes = arena_take(to->arena, value->type->size, 1);
    value_write(value, bytes);
    return (Text){(const char *)bytes, value->type->size};
}

static bool is_zero(Text bytes) {
    for (size_t i = 0; i < bytes.size; i++) {
        if (bytes.at[i] != 0) {
            return false;
        }
    }
    return true;
}

// Brings an integer of 8 or 16 bits back into its range.
static void wrap(const Emitter *to, const Type *type) {
    switch (type_storage(type)->kind) {
    case TYPE_I8:
        put(to, OP_I32_EXTEND8_S, 0);
        break;
    case TYPE_I16:
        put(to, OP_I32_EXTEND16_S, 0);
        break;
    case TYPE_U8:
    case TYPE_U16:
        put(to, OP_I32_CONST, type->size == 1 ? 0xFF : 0xFFFF);
        put(to, OP_I32_AND, 0);
        break;
    default:
        break;
    }
}

// Turns every NaN on the stack into the one that the memory and the host may see.
static void replace_nan(const Emitter *to, const Type *type) {
    if (type_is_float(type)) {
        call_helper(to, type->kind == TYPE_F32 ? HELPER_NAN32 : HELPER_NAN64, 0, nullptr);
    }
}

// A value on its way to the memory or to the host. Constants, loads and results of the host hold
// the one NaN already.
static void emit_outward(Emitter *to, const Expr *expr) {
    emit_scalar(to, expr);
    const bool ready = expr->kind == EXPR_FLOAT || expr->kind == EXPR_FIELD || expr->kind == EXPR_INDEX ||
                       expr->meaning == MEANS_CONST || expr->meaning == MEANS_HOST;
    if (!ready) {
        replace_nan(to, expr->type);
    }
}

// Writes a value of any type to a place that no part of the expression can see.
static void emit_part(Emitter *to, const Expr *expr, Address place) {
    if (type_is_compound(expr->type)) {
        emit_into(to, expr, place);
        return;
    }
    push_base(to, place);
    emit_outward(to, expr);
    put(to, store_op(expr->type), place.offset);
}

static unsigned pick(const Type *type, unsigned i32, unsigned i64, unsigned f32, unsigned f64) {
    switch (type_wasm(type)) {
    case WASM_I64:
        return i64;
    case WASM_F32:
        return f32;
    case WASM_F64:
        return f64;
    default:
        return i32;
    }
}

static uint64_t smallest(const Type *type) {
    return UINT64_MAX << (8 * type->size - 1);
}

static void emit_divide(const Emitter *to, TokenKind op, const Type *type) {
    unsigned code = 0;
    if (type_is_signed(type)) {
        code = op == MARK_DIV ? pick(type, OP_I32_DIV_S, OP_I64_DIV_S, 0, 0)
                              : pick(type, OP_I32_REM_S, OP_I64_REM_S, 0, 0);
        if (op == MARK_DIV) {
            push_constant(to, type, smallest(type));
        }
    } else {
        code = op == MARK_DIV ? pick(type, OP_I32_DIV_U, OP_I64_DIV_U, 0, 0)
                              : pick(type, OP_I32_REM_U, OP_I64_REM_U, 0, 0);
    }
    call_helper(to, HELPER_DIVIDE, code, nullptr);
}

static void emit_shift(const Emitter *to, TokenKind op, const Type *type) {
    if (type->size < 4) {
        put(to, OP_I32_CONST, 8 * type->size - 1);
        put(to, OP_I32_AND, 0);
    }
    unsigned code = pick(type, OP_I32_SHL, OP_I64_SHL, 0, 0);
    if (op == MARK_SHR) {
        code = type_is_signed(type) ? pick(type, OP_I32_SHR_S, OP_I64_SHR_S, 0, 0)
                                    : pick(type, OP_I32_SHR_U, OP_I64_SHR_U, 0, 0);
    }
    put(to, code, 0);
}

// Combines the two operands on the stack.
static void emit_arithmetic(const Emitter *to, TokenKind op, const Type *type) {
    switch (op) {
    case MARK_ADD:
        put(to, pick(type, OP_I32_ADD, OP_I64_ADD, OP_F32_ADD, OP_F64_ADD), 0);
        break;
    case MARK_SUB:
        put(to, pick(type, OP_I32_SUB, OP_I64_SUB, OP_F32_SUB, OP_F64_SUB), 0);
        break;
    case MARK_MUL:
        put(to, pick(type, OP_I32_MUL, OP_I64_MUL, OP_F32_MUL, OP_F64_MUL), 0);
        break;
    case MARK_DIV:
    case MARK_REM:
        if (type_is_float(type)) {
            put(to, type->kind == TYPE_F32 ? OP_F32_DIV : OP_F64_DIV, 0);
        } else {
            emit_divide(to, op, type);
        }
        break;
    case MARK_BIT_AND:
        put(to, pick(type, OP_I32_AND, OP_I64_AND, 0, 0), 0);
        break;
    case MARK_BIT_OR:
        put(to, pick(type, OP_I32_OR, OP_I64_OR, 0, 0), 0);
        break;
    case MARK_BIT_XOR:
        put(to, pick(type, OP_I32_XOR, OP_I64_XOR, 0, 0), 0);
        break;
    default: // MARK_SHL and MARK_SHR
        emit_shift(to, op, type);
        break;
    }
    // The other operators keep operands that are in range in range.
    if (op == MARK_ADD || op == MARK_SUB || op == MARK_MUL || op == MARK_SHL) {
        wrap(to, type);
    }
}

static unsigned order_op(TokenKind op, const Type *type) {
    const bool sign = type_is_signed(type);
    switch (op) {
    case MARK_LESS:
        return sign ? pick(type, OP_I32_LT_S, OP_I64_LT_S, 0, 0)
                    : pick(type, OP_I32_LT_U, OP_I64_LT_U, OP_F32_LT, OP_F64_LT);
    case MARK_LESS_EQUAL:
        return sign ? pick(type, OP_I32_LE_S, OP_I64_LE_S, 0, 0)
                    : pick(type, OP_I32_LE_U, OP_I64_LE_U, OP_F32_LE, OP_F64_LE);
    case MARK_GREATER:
        return sign ? pick(type, OP_I32_GT_S, OP_I64_GT_S, 0, 0)
                    : pick(type, OP_I32_GT_U, OP_I64_GT_U, OP_F32_GT, OP_F64_GT);
    default: // MARK_GREATER_EQUAL
        return sign ? pick(type, OP_I32_GE_S, OP_I64_GE_S, 0, 0)
                    : pick(type, OP_I32_GE_U, OP_I64_GE_U, OP_F32_GE, OP_F64_GE);
    }
}

// The right side of && and || is a run of its own, and so is what comes after it.
static void emit_logic(Emitter *to, const Expr *expr) {
    emit_scalar(to, expr->left);
    open_block(to, OP_IF, WASM_I32);
    if (expr->op == MARK_OR) {
        put(to, OP_I32_CONST, 1);
        put(to, OP_ELSE, 0);
    }
    begin_run(to);
    emit_scalar(to, expr->right);
    if (expr->op == MARK_AND) {
        put(to, OP_ELSE, 0);
        put(to, OP_I32_CONST, 0);
    }
    close_block(to);
    begin_run(to);
}

static bool has_function_call(const Expr *expr) {
    if (expr == nullptr) {
        return false;
    }
    if (expr->meaning == MEANS_FUNCTION || has_function_call(expr->left) || has_function_call(expr->right)) {
        return true;
    }
    for (const Expr *arg = expr->args; arg != nullptr; arg = arg->next) {
        if (has_function_call(arg)) {
            return true;
        }
    }
    return false;
}

// Copies a value to a place of its own, which later code cannot change.
static Address emit_snapshot(Emitter *to, const Expr *expr) {
    const Address place = {.base = AT_FRAME, .place = take_frame(to, expr->type)};
    emit_into(to, expr, place);
    return place;
}

static void emit_equality(Emitter *to, const Expr *expr) {
    const Type *type = expr->left->type;
    if (type_is_compound(type)) {
        charge_bytes(to, type);
        const Address left =
            has_function_call(expr->right) ? emit_snapshot(to, expr->left) : emit_address(to, expr->left);
        const Address right = emit_address(to, expr->right);
        push_address(to, left);
        push_address(to, right);
        call_helper(to, HELPER_EQUAL, 0, type);
    } else {
        emit_scalar(to, expr->left);
        emit_scalar(to, expr->right);
        put(to, equal_op(type), 0);
    }
    if (expr->op == MARK_UNEQUAL) {
        put(to, OP_I32_EQZ, 0);
    }
}

static void emit_binary(Emitter *to, const Expr *expr) {
    if (expr->op == MARK_AND || expr->op == MARK_OR) {
        emit_logic(to, expr);
        return;
    }
    if (expr->op == MARK_EQUAL || expr->op == MARK_UNEQUAL) {
        emit_equality(to, expr);
        return;
    }
    emit_scalar(to, expr->left);
    emit_scalar(to, expr->right);
    if (expr->type->kind == TYPE_BOOL) {
        put(to, order_op(expr->op, expr->left->type), 0);
    } else {
        emit_arithmetic(to, expr->op, expr->type);
    }
}

static void emit_unary(Emitter *to, const Expr *expr) {
    const Type *type = expr->type;
    if (expr->op == MARK_SUB && !type_is_float(type)) {
        push_constant(to, type, 0);
        emit_scalar(to, expr->left);
        emit_arithmetic(to, MARK_SUB, type);
        return;
    }
    emit_scalar(to, expr->left);
    if (expr->op == MARK_NOT) {
        put(to, OP_I32_EQZ, 0);
    } else if (expr->op == MARK_SUB) {
        put(to, type->kind == TYPE_F32 ? OP_F32_NEG : OP_F64_NEG, 0);
    } else {
        push_constant(to, type, UINT64_MAX);
        emit_arithmetic(to, MARK_BIT_XOR, type);
        wrap(to, type);
    }
}

// Clamps an i32 on the stack to an integer of 8 or 16 bits.
static void emit_clamp(const Emitter *to, const Type *type) {
    const uint32_t value = add_local(to->arena, to->code, WASM_I32);
    const bool sign = type_is_signed(type);
    const uint64_t high = sign ? ~smallest(type) : (1ULL << (8 * type->size)) - 1;
    put(to, OP_LOCAL_TEE, value);
    put(to, OP_I32_CONST, high);
    put(to, OP_LOCAL_GET, value);
    put(to, OP_I32_CONST, high);
    put(to, sign ? OP_I32_LT_S : OP_I32_LT_U, 0);
    put(to, OP_SELECT, 0);
    if (sign) {
        put(to, OP_LOCAL_TEE, value);
        put(to, OP_I32_CONST, smallest(type));
        put(to, OP_LOCAL_GET, value);
        put(to, OP_I32_CONST, smallest(type));
        put(to, OP_I32_GT_S, 0);
        put(to, OP_SELECT, 0);
    }
}

static unsigned from_integer_op(const Type *from, const Type *type) {
    const bool single = type->kind == TYPE_F32;
    if (type_is_signed(from)) {
        return single ? pick(from, OP_F32_CONVERT_I32_S, OP_F32_CONVERT_I64_S, 0, 0)
                      : pick(from, OP_F64_CONVERT_I32_S, OP_F64_CONVERT_I64_S, 0, 0);
    }
    return single ? pick(from, OP_F32_CONVERT_I32_U, OP_F32_CONVERT_I64_U, 0, 0)
                  : pick(from, OP_F64_CONVERT_I32_U, OP_F64_CONVERT_I64_U, 0, 0);
}

static void emit_cast(Emitter *to, const Expr *expr) {
    const Type *from = type_storage(expr->left->type);
    const Type *type = expr->type;
    emit_scalar(to, expr->left);
    if (from == type) {
        return;
    }
    const bool wide = from->size == 8;
    if (type_is_float(type)) {
        const unsigned between = type->kind == TYPE_F64 ? OP_F64_PROMOTE_F32 : OP_F32_DEMOTE_F64;
        put(to, type_is_float(from) ? between : from_integer_op(from, type), 0);
    } else if (type_is_float(from)) {
        // The conversions stand in the order signed, unsigned, first from f32 and then from f64.
        const unsigned first = type->size == 8 ? OP_I64_TRUNC_SAT_F32_S : OP_I32_TRUNC_SAT_F32_S;
        put(to, first + (wide ? 2 : 0) + (type_is_signed(type) ? 0 : 1), 0);
        if (type->size < 4) {
            emit_clamp(to, type);
        }
    } else if (type->size == 8) {
        if (!wide) {
            put(to, type_is_signed(from) ? OP_I64_EXTEND_I32_S : OP_I64_EXTEND_I32_U, 0);
        }
    } else {
        if (wide) {
            put(to, OP_I32_WRAP_I64, 0);
        }
        wrap(to, type);
    }
}

static void emit_least_or_most(Emitter *to, const Expr *expr) {
    const Type *type = expr->type;
    const bool least = expr->builtin == BUILTIN_MIN;
    emit_scalar(to, expr->args);
    if (type_is_float(type)) {
        emit_scalar(to, expr->args->next);
        put(to, least ? pick(type, 0, 0, OP_F32_MIN, OP_F64_MIN) : pick(type, 0, 0, OP_F32_MAX, OP_F64_MAX), 0);
        return;
    }
    const uint32_t first = add_local(to->arena, to->code, type_wasm(type));
    const uint32_t second = add_local(to->arena, to->code, type_wasm(type));
    put(to, OP_LOCAL_SET, first);
    emit_scalar(to, expr->args->next);
    put(to, OP_LOCAL_SET, second);
    put(to, OP_LOCAL_GET, first);
    put(to, OP_LOCAL_GET, second);
    put(to, OP_LOCAL_GET, first);
    put(to, OP_LOCAL_GET, second);
    put(to, order_op(least ? MARK_LESS : MARK_GREATER, type), 0);
    put(to, OP_SELECT, 0);
}

static void emit_abs(Emitter *to, const Expr *expr) {
    const Type *type = expr->type;
    emit_scalar(to, expr->args);
    if (type_is_float(type)) {
        put(to, type->kind == TYPE_F32 ? OP_F32_ABS : OP_F64_ABS, 0);
    } else if (type_is_signed(type)) {
        const uint32_t value = add_local(to->arena, to->code, type_wasm(type));
        put(to, OP_LOCAL_SET, value);
        push_constant(to, type, 0);
        put(to, OP_LOCAL_GET, value);
        emit_arithmetic(to, MARK_SUB, type);
        put(to, OP_LOCAL_GET, value);
        put(to, OP_LOCAL_GET, value);
        push_constant(to, type, 0);
        put(to, order_op(MARK_LESS, type), 0);
        put(to, OP_SELECT, 0);
    }
}

static unsigned rounding_op(Builtin builtin, const Type *type) {
    switch (builtin) {
    case BUILTIN_SQRT:
        return pick(type, 0, 0, OP_F32_SQRT, OP_F64_SQRT);
    case BUILTIN_FLOOR:
        return pick(type, 0, 0, OP_F32_FLOOR, OP_F64_FLOOR);
    case BUILTIN_CEIL:
        return pick(type, 0, 0, OP_F32_CEIL, OP_F64_CEIL);
    case BUILTIN_TRUNC:
        return pick(type, 0, 0, OP_F32_TRUNC, OP_F64_TRUNC);
    default: // BUILTIN_ROUND_EVEN
        return pick(type, 0, 0, OP_F32_NEAREST, OP_F64_NEAREST);
    }
}

static void emit_builtin(Emitter *to, const Expr *expr) {
    if (expr->builtin == BUILTIN_MIN || expr->builtin == BUILTIN_MAX) {
        emit_least_or_most(to, expr);
    } else if (expr->builtin == BUILTIN_ABS) {
        emit_abs(to, expr);
    } else if (expr->builtin == BUILTIN_LEN) {
        // The array is still evaluated, since a call in it may change the state.
        (void)emit_address(to, expr->args);
        put(to, OP_I32_CONST, expr->args->type->count);
    } else {
        emit_scalar(to, expr->args);
        put(to, rounding_op(expr->builtin, expr->type), 0);
    }
}

static uint32_t import_number(Output *out, const HostFunction *function) {
    for (uint32_t i = 0; i < out->import_count; i++) {
        if (out->imports[i] == function) {
            return i;
        }
    }
    if (out->import_count == out->import_room) {
        const uint32_t room = 2 * out->import_room + 16;
        const HostFunction **grown = (const HostFunction **)arena_take(out->arena, room, sizeof *grown);
        if (out->import_count > 0) {
            memcpy((void *)grown, (const void *)out->imports, out->import_count * sizeof *grown);
        }
        out->imports = grown;
        out->import_room = room;
    }
    out->imports[out->import_count] = function;
    return out->import_count++;
}

static void emit_argument(Emitter *to, const Expr *arg, bool to_host) {
    if (arg->type->kind == TYPE_STR) {
        Value value = {};
        (void)constant_value(to->arena, arg, &value);
        push_base(to, data_address(to, value.text));
        put(to, OP_I32_CONST, value.text.size);
    } else if (type_is_compound(arg->type)) {
        charge_bytes(to, arg->type);
        push_address(to, emit_snapshot(to, arg));
    } else if (to_host) {
        emit_outward(to, arg);
    } else {
        emit_scalar(to, arg);
    }
}

// Calls a function of the source or of the host. A compound result goes to the place.
static void emit_call(Emitter *to, const Expr *expr, const Address *place) {
    if (expr->meaning == MEANS_BUILTIN) {
        emit_builtin(to, expr);
        return;
    }
    const bool to_host = expr->meaning == MEANS_HOST;
    if (!to_host && expr->function->entity != nullptr) {
        put(to, OP_LOCAL_GET, 0);
    }
    for (const Expr *arg = expr->args; arg != nullptr; arg = arg->next) {
        emit_argument(to, arg, to_host);
    }
    if (place != nullptr) {
        push_address(to, *place);
    }
    if (to_host) {
        charge(to, expr->host->cost);
        put_ref(to, OP_CALL, REF_IMPORT, import_number(to->out, expr->host));
        return;
    }
    const Code *code = expr->function->emitted;
    put_ref(to, OP_CALL, REF_FUNCTION, code->number);
    begin_run(to);
}

static void emit_scalar(Emitter *to, const Expr *expr) {
    const uint32_t line = to->line;
    to->line = expr->range.line;
    Value value = {};
    switch (expr->kind) {
    case EXPR_SELF:
        put(to, OP_LOCAL_GET, 0);
        break;
    case EXPR_PATH:
        if (expr->meaning == MEANS_LOCAL) {
            put(to, OP_LOCAL_GET, expr->local->place);
            break;
        }
        [[fallthrough]];
    case EXPR_INT:
    case EXPR_FLOAT:
    case EXPR_BOOL:
        (void)constant_value(to->arena, expr, &value);
        push_constant(to, expr->type, value.bits);
        break;
    case EXPR_CALL:
        emit_call(to, expr, nullptr);
        break;
    case EXPR_UNARY:
        emit_unary(to, expr);
        break;
    case EXPR_BINARY:
        emit_binary(to, expr);
        break;
    case EXPR_CAST:
        emit_cast(to, expr);
        break;
    default: { // EXPR_FIELD and EXPR_INDEX, since the others are no scalars
        const Address address = emit_address(to, expr);
        push_base(to, address);
        put(to, load_op(expr->type), address.offset);
        break;
    }
    }
    to->line = line;
}

static Address emit_element(Emitter *to, const Expr *expr) {
    const Address base = emit_address(to, expr->left);
    const uint32_t size = expr->type->size;
    Value value = {};
    if (constant_value(to->arena, expr->right, &value)) {
        return moved(base, (uint32_t)value.bits * size);
    }
    emit_scalar(to, expr->right);
    put(to, OP_I32_CONST, expr->left->type->count);
    call_helper(to, expr->right->type->size == 8 ? HELPER_INDEX64 : HELPER_INDEX32, 0, nullptr);
    if (size != 1) {
        put(to, OP_I32_CONST, size);
        put(to, OP_I32_MUL, 0);
    }
    push_base(to, base);
    put(to, OP_I32_ADD, 0);
    const uint32_t local = add_local(to->arena, to->code, WASM_I32);
    put(to, OP_LOCAL_SET, local);
    return (Address){.base = AT_LOCAL, .place = local, .offset = base.offset};
}

// Finds where a value stands. One that stands nowhere gets a place in the frame.
static Address emit_address(Emitter *to, const Expr *expr) {
    const uint32_t line = to->line;
    to->line = expr->range.line;
    Address address = {};
    if (expr->meaning == MEANS_STATE) {
        address = (Address){.base = AT_RECORD, .offset = expr->field->offset};
    } else if (expr->kind == EXPR_FIELD) {
        address = moved(emit_address(to, expr->left), expr->field->offset);
    } else if (expr->kind == EXPR_INDEX) {
        address = emit_element(to, expr);
    } else if (expr->meaning == MEANS_LOCAL) {
        address = (Address){.base = expr->local->in_frame ? AT_FRAME : AT_LOCAL, .place = expr->local->place};
    } else if (expr->meaning == MEANS_CONST) {
        address = data_address(to, bytes_of(to, expr->constant->known));
    } else {
        address = emit_snapshot(to, expr);
    }
    to->line = line;
    return address;
}

static bool has_padding(const Type *type) {
    uint32_t used = 0;
    for (uint32_t i = 0; i < type->count; i++) {
        used += type->fields[i].type->size;
    }
    return used < type->size;
}

// Writes the first element and copies it to the others.
static void emit_repeat(Emitter *to, const Expr *expr, Address place) {
    const uint32_t size = expr->left->type->size;
    emit_part(to, expr->left, place);
    if (expr->type->count == 1) {
        return;
    }
    const uint32_t next = add_local(to->arena, to->code, WASM_I32);
    put(to, OP_I32_CONST, size);
    put(to, OP_LOCAL_SET, next);
    open_block(to, OP_LOOP, WASM_EMPTY);
    push_address(to, place);
    put(to, OP_LOCAL_GET, next);
    put(to, OP_I32_ADD, 0);
    push_address(to, place);
    put(to, OP_I32_CONST, size);
    put(to, OP_MEMORY_COPY, 0);
    put(to, OP_LOCAL_GET, next);
    put(to, OP_I32_CONST, size);
    put(to, OP_I32_ADD, 0);
    put(to, OP_LOCAL_TEE, next);
    put(to, OP_I32_CONST, expr->type->size);
    put(to, OP_I32_LT_U, 0);
    put(to, OP_BR_IF, 0);
    close_block(to);
}

// Writes a constant struct or array. A large repeated value stays code, so it does not fill the file.
static bool emit_constant(const Emitter *to, const Expr *expr, Address place) {
    Value value = {};
    const bool literal = expr->kind == EXPR_LIST || expr->kind == EXPR_REPEAT || expr->meaning == MEANS_STRUCT;
    if (!literal || !constant_value(to->arena, expr, &value)) {
        return false;
    }
    const Text bytes = bytes_of(to, &value);
    if (is_zero(bytes)) {
        clear(to, place, expr->type->size);
        return true;
    }
    if (expr->kind == EXPR_REPEAT && bytes.size > LARGEST_REPEAT) {
        return false;
    }
    copy(to, place, data_address(to, bytes), expr->type->size);
    return true;
}

// Writes a struct or an array to a place. The place must not be visible to a literal or a call.
static void emit_into(Emitter *to, const Expr *expr, Address place) {
    const uint32_t line = to->line;
    to->line = expr->range.line;
    if (emit_constant(to, expr, place)) {
        to->line = line;
        return;
    }
    if (expr->kind == EXPR_REPEAT) {
        emit_repeat(to, expr, place);
    } else if (expr->kind == EXPR_LIST) {
        uint32_t offset = 0;
        for (const Expr *arg = expr->args; arg != nullptr; arg = arg->next) {
            emit_part(to, arg, moved(place, offset));
            offset += arg->type->size;
        }
    } else if (expr->meaning == MEANS_STRUCT) {
        if (has_padding(expr->type)) {
            clear(to, place, expr->type->size);
        }
        for (const Expr *arg = expr->args; arg != nullptr; arg = arg->next) {
            emit_part(to, arg, moved(place, arg->target->offset));
        }
    } else if (expr->kind == EXPR_CALL) {
        emit_call(to, expr, &place);
    } else {
        copy(to, place, emit_address(to, expr), expr->type->size);
    }
    to->line = line;
}

static void emit_let(Emitter *to, Statement *statement) {
    Local *local = &statement->local;
    if (type_is_compound(local->type)) {
        local->in_frame = true;
        local->place = take_frame(to, local->type);
        charge_bytes(to, local->type);
        emit_into(to, statement->value, (Address){.base = AT_FRAME, .place = local->place});
        return;
    }
    emit_scalar(to, statement->value);
    local->place = add_local(to->arena, to->code, type_wasm(local->type));
    put(to, OP_LOCAL_SET, local->place);
}

// The operator in front of the = of an assignment.
static TokenKind plain_op(TokenKind op) {
    switch (op) {
    case MARK_ADD_SET:
        return MARK_ADD;
    case MARK_SUB_SET:
        return MARK_SUB;
    case MARK_MUL_SET:
        return MARK_MUL;
    case MARK_DIV_SET:
        return MARK_DIV;
    case MARK_REM_SET:
        return MARK_REM;
    case MARK_AND_SET:
        return MARK_BIT_AND;
    case MARK_OR_SET:
        return MARK_BIT_OR;
    case MARK_XOR_SET:
        return MARK_BIT_XOR;
    case MARK_SHL_SET:
        return MARK_SHL;
    default:
        return MARK_SHR;
    }
}

static void emit_assign(Emitter *to, const Statement *statement) {
    const Expr *place = statement->place;
    const Expr *value = statement->value;
    const Type *type = place->type;
    if (type_is_compound(type)) {
        charge_bytes(to, type);
        const Address address = emit_address(to, place);
        // The new value is whole before the place changes, since it may read the old one.
        const Address from = emit_address(to, value);
        copy(to, address, from, type->size);
        return;
    }
    if (place->meaning == MEANS_LOCAL) {
        if (statement->op != MARK_SET) {
            put(to, OP_LOCAL_GET, place->local->place);
        }
        emit_scalar(to, value);
        if (statement->op != MARK_SET) {
            emit_arithmetic(to, plain_op(statement->op), type);
        }
        put(to, OP_LOCAL_SET, place->local->place);
        return;
    }
    const Address address = emit_address(to, place);
    if (statement->op == MARK_SET) {
        emit_part(to, value, address);
        return;
    }
    push_base(to, address);
    push_base(to, address);
    put(to, load_op(type), address.offset);
    emit_scalar(to, value);
    emit_arithmetic(to, plain_op(statement->op), type);
    replace_nan(to, type);
    put(to, store_op(type), address.offset);
}

static void emit_if(Emitter *to, const Statement *statement) {
    emit_scalar(to, statement->value);
    open_block(to, OP_IF, WASM_EMPTY);
    begin_run(to);
    emit_block(to, statement->block);
    if (statement->otherwise != nullptr) {
        put(to, OP_ELSE, 0);
        begin_run(to);
        emit_statement(to, statement->otherwise);
    }
    close_block(to);
    begin_run(to);
}

static void emit_match(Emitter *to, const Statement *statement) {
    const Type *type = statement->value->type;
    const uint32_t subject = add_local(to->arena, to->code, type_wasm(type));
    emit_scalar(to, statement->value);
    put(to, OP_LOCAL_SET, subject);
    open_block(to, OP_BLOCK, WASM_EMPTY);
    for (const Arm *arm = statement->arms; arm != nullptr; arm = arm->next) {
        to->line = arm->range.line;
        open_block(to, OP_BLOCK, WASM_EMPTY);
        for (const Pattern *pattern = arm->patterns; pattern != nullptr; pattern = pattern->next) {
            put(to, OP_LOCAL_GET, subject);
            push_constant(to, type, pattern->bits);
            put(to, equal_op(type), 0);
            if (pattern != arm->patterns) {
                put(to, OP_I32_OR, 0);
            }
        }
        if (arm->patterns != nullptr) {
            put(to, OP_I32_EQZ, 0);
            put(to, OP_BR_IF, 0);
        }
        begin_run(to);
        emit_block(to, arm->block);
        put(to, OP_BR, 1);
        close_block(to);
    }
    close_block(to);
    begin_run(to);
}

// Emits the body of a loop. break leaves the block of the given depth and continue goes to the
// innermost block that is open now.
static void emit_loop_body(Emitter *to, const Block *block, uint32_t break_to) {
    const uint32_t outer_break = to->break_to;
    const uint32_t outer_continue = to->continue_to;
    to->break_to = break_to;
    to->continue_to = to->depth;
    emit_block(to, block);
    to->break_to = outer_break;
    to->continue_to = outer_continue;
}

static void emit_while(Emitter *to, const Statement *statement) {
    open_block(to, OP_BLOCK, WASM_EMPTY);
    const uint32_t outer = to->depth;
    open_block(to, OP_LOOP, WASM_EMPTY);
    begin_run(to);
    emit_scalar(to, statement->value);
    put(to, OP_I32_EQZ, 0);
    put(to, OP_BR_IF, 1);
    begin_run(to);
    charge(to, 1);
    emit_loop_body(to, statement->block, outer);
    put(to, OP_BR, 0);
    close_block(to);
    close_block(to);
    begin_run(to);
}

static void emit_for(Emitter *to, Statement *statement) {
    const Type *type = statement->local.type;
    emit_scalar(to, statement->value);
    const uint32_t next = add_local(to->arena, to->code, type_wasm(type));
    put(to, OP_LOCAL_SET, next);
    emit_scalar(to, statement->bound);
    const uint32_t end = add_local(to->arena, to->code, type_wasm(type));
    put(to, OP_LOCAL_SET, end);
    statement->local.place = next;
    open_block(to, OP_BLOCK, WASM_EMPTY);
    const uint32_t outer = to->depth;
    open_block(to, OP_LOOP, WASM_EMPTY);
    put(to, OP_LOCAL_GET, next);
    put(to, OP_LOCAL_GET, end);
    put(to, order_op(MARK_GREATER_EQUAL, type), 0);
    put(to, OP_BR_IF, 1);
    begin_run(to);
    charge(to, 1);
    open_block(to, OP_BLOCK, WASM_EMPTY);
    emit_loop_body(to, statement->block, outer);
    close_block(to);
    put(to, OP_LOCAL_GET, next);
    push_constant(to, type, 1);
    put(to, pick(type, OP_I32_ADD, OP_I64_ADD, 0, 0), 0);
    put(to, OP_LOCAL_SET, next);
    put(to, OP_BR, 0);
    close_block(to);
    close_block(to);
    begin_run(to);
}

static void emit_return(Emitter *to, const Statement *statement) {
    if (statement->value != nullptr && type_is_compound(statement->value->type)) {
        // The caller gives the address last, and nothing here can see that place.
        charge_bytes(to, statement->value->type);
        emit_into(to, statement->value, (Address){.base = AT_LOCAL, .place = to->code->type.count - 1});
    } else if (statement->value != nullptr) {
        emit_scalar(to, statement->value);
    }
    put(to, OP_RETURN, 0);
}

static void emit_statement(Emitter *to, Statement *statement) {
    to->line = statement->range.line;
    if (statement->kind != STATEMENT_BLOCK) {
        charge(to, 1);
    }
    switch (statement->kind) {
    case STATEMENT_LET:
        emit_let(to, statement);
        break;
    case STATEMENT_ASSIGN:
        emit_assign(to, statement);
        break;
    case STATEMENT_CALL:
        emit_call(to, statement->value, nullptr);
        break;
    case STATEMENT_IF:
        emit_if(to, statement);
        break;
    case STATEMENT_MATCH:
        emit_match(to, statement);
        break;
    case STATEMENT_WHILE:
        emit_while(to, statement);
        break;
    case STATEMENT_FOR:
        emit_for(to, statement);
        break;
    case STATEMENT_RETURN:
        emit_return(to, statement);
        break;
    case STATEMENT_BREAK:
        put(to, OP_BR, to->depth - to->break_to);
        break;
    case STATEMENT_CONTINUE:
        put(to, OP_BR, to->depth - to->continue_to);
        break;
    case STATEMENT_BLOCK:
        emit_block(to, statement->block);
        break;
    }
}

static void emit_block(Emitter *to, const Block *block) {
    for (Statement *statement = block->first; statement != nullptr; statement = statement->next) {
        emit_statement(to, statement);
    }
}

static void emit_function(Output *out, Function *function) {
    Emitter to = {.out = out, .arena = out->arena, .code = function->emitted, .line = function->range.line};
    uint32_t place = function->entity != nullptr ? 1 : 0;
    for (Param *param = function->params; param != nullptr; param = param->next) {
        param->local.place = place++;
    }
    begin_run(&to);
    charge(&to, 1);
    emit_block(&to, function->body);
    if (to.code->type.result != WASM_NONE) {
        // The checker knows that no path comes here.
        put(&to, OP_UNREACHABLE, 0);
    }
}

static void add_function(Output *out, Function *function) {
    uint32_t count = 0;
    for (const Param *param = function->params; param != nullptr; param = param->next) {
        count++;
    }
    TypeField *params = arena_take(out->arena, count, sizeof *params);
    uint32_t next = 0;
    for (const Param *param = function->params; param != nullptr; param = param->next) {
        params[next++].type = param->local.type;
    }
    Code *code = arena_take(out->arena, 1, sizeof *code);
    code->type = signature_of(out->arena, function->entity != nullptr, params, count, function->result);
    code->number = out->function_count;
    function->emitted = code;
    out->functions[out->function_count++] = function;
}

void emit_functions(Output *out) {
    const File *file = &out->program->file;
    size_t count = 0;
    for (const Function *function = file->functions; function != nullptr; function = function->next) {
        count++;
    }
    for (const EntityDecl *entity = file->entities; entity != nullptr; entity = entity->next) {
        for (const Function *function = entity->functions; function != nullptr; function = function->next) {
            count++;
        }
    }
    out->functions = (Function **)arena_take(out->arena, count, sizeof *out->functions);
    for (Function *function = file->functions; function != nullptr; function = function->next) {
        add_function(out, function);
    }
    for (const EntityDecl *entity = file->entities; entity != nullptr; entity = entity->next) {
        for (Function *function = entity->functions; function != nullptr; function = function->next) {
            add_function(out, function);
        }
    }
    for (uint32_t i = 0; i < out->function_count; i++) {
        emit_function(out, out->functions[i]);
    }
}
