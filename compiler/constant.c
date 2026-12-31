// Evaluates constant expressions with the results that the module would give.
#include "check.h"

#include "numbers.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

uint64_t wrap_integer(const Type *type, uint64_t bits) {
    const Type *storage = type_storage(type);
    if (storage->size == 8) {
        return bits;
    }
    const unsigned width = 8 * storage->size;
    const uint64_t low = bits & (UINT64_MAX >> (64 - width));
    const bool negative = type_is_signed(storage) && (low >> (width - 1) & 1U) != 0;
    return negative ? low | UINT64_MAX << width : low;
}

bool read_float(Arena *arena, Text digits, const Type *type, uint64_t *bits) {
    char *plain = arena_take(arena, digits.size + 1, 1);
    size_t size = 0;
    for (size_t i = 0; i < digits.size; i++) {
        if (digits.at[i] != '_') {
            plain[size++] = digits.at[i];
        }
    }
    // Each function rounds once, straight to its type.
    if (type->kind == TYPE_F32) {
        const float value = strtof(plain, nullptr);
        *bits = f32_bits(value);
        return isfinite(value);
    }
    const double value = strtod(plain, nullptr);
    *bits = f64_bits(value);
    return isfinite(value);
}

static double as_double(const Value *value) {
    return value->type->kind == TYPE_F32 ? (double)f32_of_bits((uint32_t)value->bits) : f64_of_bits(value->bits);
}

static const Value *part_of(const Value *value, uint32_t index) {
    return &value->parts[value->repeated ? 0 : index];
}

static bool equal(const Value *a, const Value *b) {
    if (type_is_float(a->type)) {
        return as_double(a) == as_double(b);
    }
    if (!type_is_compound(a->type)) {
        return a->bits == b->bits;
    }
    const uint32_t count = a->repeated && b->repeated ? 1 : a->type->count;
    for (uint32_t i = 0; i < count; i++) {
        if (!equal(part_of(a, i), part_of(b, i))) {
            return false;
        }
    }
    return true;
}

static bool compare(TokenKind op, const Value *a, const Value *b) {
    bool less = false;
    bool same = false;
    if (type_is_float(a->type)) {
        less = as_double(a) < as_double(b);
        same = as_double(a) == as_double(b);
        if (op == MARK_GREATER || op == MARK_GREATER_EQUAL) {
            less = as_double(a) > as_double(b);
        }
    } else {
        same = a->bits == b->bits;
        less = type_is_signed(a->type) ? (int64_t)a->bits < (int64_t)b->bits : a->bits < b->bits;
        if (op == MARK_GREATER || op == MARK_GREATER_EQUAL) {
            less = !less && !same;
        }
    }
    return less || (same && (op == MARK_LESS_EQUAL || op == MARK_GREATER_EQUAL));
}

static float float_result(TokenKind op, float a, float b) {
    switch (op) {
    case MARK_ADD:
        return a + b;
    case MARK_SUB:
        return a - b;
    case MARK_MUL:
        return a * b;
    default:
        return a / b;
    }
}

static double double_result(TokenKind op, double a, double b) {
    switch (op) {
    case MARK_ADD:
        return a + b;
    case MARK_SUB:
        return a - b;
    case MARK_MUL:
        return a * b;
    default:
        return a / b;
    }
}

// False for a division that faults.
static bool divide(TokenKind op, const Type *type, uint64_t a, uint64_t b, uint64_t *out) {
    if (b == 0) {
        return false;
    }
    if (!type_is_signed(type)) {
        *out = op == MARK_DIV ? a / b : a % b;
        return true;
    }
    if (b == UINT64_MAX) {
        // By -1. The smallest value has no negative of its type.
        *out = op == MARK_DIV ? wrap_integer(type, 0 - a) : 0;
        return op == MARK_REM || *out != a || a == 0;
    }
    *out = op == MARK_DIV ? (uint64_t)((int64_t)a / (int64_t)b) : (uint64_t)((int64_t)a % (int64_t)b);
    return true;
}

static bool integer_result(TokenKind op, const Type *type, uint64_t a, uint64_t b, uint64_t *out) {
    const unsigned count = (unsigned)(b & (8U * type->size - 1U));
    switch (op) {
    case MARK_ADD:
        *out = a + b;
        break;
    case MARK_SUB:
        *out = a - b;
        break;
    case MARK_MUL:
        *out = a * b;
        break;
    case MARK_DIV:
    case MARK_REM:
        return divide(op, type, a, b, out);
    case MARK_BIT_AND:
        *out = a & b;
        break;
    case MARK_BIT_OR:
        *out = a | b;
        break;
    case MARK_BIT_XOR:
        *out = a ^ b;
        break;
    case MARK_SHL:
        *out = a << count;
        break;
    default: // MARK_SHR
        *out = type_is_signed(type) ? (uint64_t)((int64_t)a >> count) : a >> count;
        break;
    }
    *out = wrap_integer(type, *out);
    return true;
}

static bool binary(Arena *arena, const Expr *expr, Value *out) {
    Value left = {};
    Value right = {};
    if (!constant_value(arena, expr->left, &left)) {
        return false;
    }
    if (expr->op == MARK_AND || expr->op == MARK_OR) {
        if ((left.bits != 0) == (expr->op == MARK_OR)) {
            out->bits = left.bits;
            // The other side must be constant too, although it does not count.
            return constant_value(arena, expr->right, &right);
        }
        const bool known = constant_value(arena, expr->right, &right);
        out->bits = right.bits;
        return known;
    }
    if (!constant_value(arena, expr->right, &right)) {
        return false;
    }
    if (expr->op == MARK_EQUAL || expr->op == MARK_UNEQUAL) {
        out->bits = equal(&left, &right) == (expr->op == MARK_EQUAL);
        return true;
    }
    if (expr->type->kind == TYPE_BOOL) {
        out->bits = compare(expr->op, &left, &right);
        return true;
    }
    if (left.type->kind == TYPE_F32) {
        const float value =
            float_result(expr->op, f32_of_bits((uint32_t)left.bits), f32_of_bits((uint32_t)right.bits));
        out->bits = f32_bits(canonical_f32(value));
        return true;
    }
    if (left.type->kind == TYPE_F64) {
        const double value = double_result(expr->op, f64_of_bits(left.bits), f64_of_bits(right.bits));
        out->bits = f64_bits(canonical_f64(value));
        return true;
    }
    return integer_result(expr->op, left.type, left.bits, right.bits, &out->bits);
}

static void unary(TokenKind op, const Value *in, Value *out) {
    if (op == MARK_NOT) {
        out->bits = in->bits == 0;
    } else if (op == MARK_BIT_NOT) {
        out->bits = wrap_integer(in->type, ~in->bits);
    } else if (in->type->kind == TYPE_F32) {
        out->bits = f32_bits(canonical_f32(-f32_of_bits((uint32_t)in->bits)));
    } else if (in->type->kind == TYPE_F64) {
        out->bits = f64_bits(canonical_f64(-f64_of_bits(in->bits)));
    } else {
        out->bits = wrap_integer(in->type, 0 - in->bits);
    }
}

static uint64_t cast(const Value *in, const Type *to) {
    const Type *from = type_storage(in->type);
    if (type_is_float(from)) {
        const double value = as_double(in);
        if (to->kind == TYPE_F32) {
            return f32_bits(canonical_f32((float)value));
        }
        if (to->kind == TYPE_F64) {
            return f64_bits(canonical_f64(value));
        }
        return type_is_signed(to) ? (uint64_t)clamp_signed(value, 8 * to->size)
                                  : clamp_unsigned(value, 8 * to->size);
    }
    if (type_is_signed(from) && to->kind == TYPE_F32) {
        return f32_bits((float)(int64_t)in->bits);
    }
    if (type_is_signed(from) && to->kind == TYPE_F64) {
        return f64_bits((double)(int64_t)in->bits);
    }
    if (to->kind == TYPE_F32) {
        return f32_bits((float)in->bits);
    }
    return to->kind == TYPE_F64 ? f64_bits((double)in->bits) : wrap_integer(to, in->bits);
}

static bool compound(Arena *arena, const Expr *expr, Value *out) {
    const uint32_t count = expr->kind == EXPR_REPEAT ? 1 : expr->type->count;
    Value *parts = arena_take(arena, count, sizeof *parts);
    out->parts = parts;
    if (expr->kind == EXPR_REPEAT) {
        out->repeated = true;
        return constant_value(arena, expr->left, &parts[0]);
    }
    uint32_t next = 0;
    for (const Expr *arg = expr->args; arg != nullptr; arg = arg->next) {
        const uint32_t index = expr->kind == EXPR_CALL ? (uint32_t)(arg->target - expr->type->fields) : next++;
        if (!constant_value(arena, arg, &parts[index])) {
            return false;
        }
    }
    return true;
}

static bool part(Arena *arena, const Expr *expr, Value *out) {
    Value base = {};
    if (expr->meaning == MEANS_STATE || !constant_value(arena, expr->left, &base)) {
        return false;
    }
    if (expr->kind == EXPR_FIELD) {
        *out = *part_of(&base, (uint32_t)(expr->field - base.type->fields));
        return true;
    }
    Value index = {};
    if (!constant_value(arena, expr->right, &index) || index.bits >= base.type->count) {
        return false;
    }
    *out = *part_of(&base, (uint32_t)index.bits);
    return true;
}

bool constant_value(Arena *arena, const Expr *expr, Value *out) {
    Value operand = {};
    *out = (Value){.type = expr->type};
    if (expr->type == nullptr) {
        return false;
    }
    switch (expr->kind) {
    case EXPR_INT:
        out->bits = wrap_integer(expr->type, expr->negative ? 0 - expr->number : expr->number);
        return true;
    case EXPR_BOOL:
        out->bits = expr->number;
        return true;
    case EXPR_FLOAT:
        return read_float(arena, expr->text, expr->type, &out->bits);
    case EXPR_STRING:
        out->text = expr->text;
        return true;
    case EXPR_PATH:
        if (expr->meaning == MEANS_VARIANT) {
            out->bits = expr->variant;
            return true;
        }
        if (expr->meaning == MEANS_CONST && expr->constant->known != nullptr) {
            *out = *expr->constant->known;
            return true;
        }
        return false;
    case EXPR_CALL:
        return expr->meaning == MEANS_STRUCT && compound(arena, expr, out);
    case EXPR_LIST:
    case EXPR_REPEAT:
        return compound(arena, expr, out);
    case EXPR_UNARY:
        if (!constant_value(arena, expr->left, &operand)) {
            return false;
        }
        unary(expr->op, &operand, out);
        return true;
    case EXPR_BINARY:
        return binary(arena, expr, out);
    case EXPR_CAST:
        if (!constant_value(arena, expr->left, &operand)) {
            return false;
        }
        out->bits = cast(&operand, expr->type);
        return true;
    case EXPR_FIELD:
    case EXPR_INDEX:
        return part(arena, expr, out);
    default: // EXPR_SELF
        return false;
    }
}

void value_write(const Value *value, uint8_t *to) {
    const Type *type = value->type;
    if (!type_is_compound(type)) {
        memcpy(to, &value->bits, type->size);
        return;
    }
    for (uint32_t i = 0; i < type->count; i++) {
        const size_t offset = type->kind == TYPE_STRUCT ? type->fields[i].offset : (size_t)i * type->element->size;
        value_write(part_of(value, i), to + offset);
    }
}
