// The interpreter. Each operation gives the same bits on every machine that has IEEE 754 floats:
// signed arithmetic is done unsigned, a NaN that an operation makes is the canonical one, and the
// build turns contraction off.
#include "machine.h"

#include "numbers.h"

#include <math.h>
#include <string.h>

static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "the MoA runtime needs a little endian machine");

static float to_f32(uint64_t slot) {
    return f32_of_bits((uint32_t)slot);
}

// An i32 fills the low half of a slot. The high half is 0.
static uint32_t bits_of_i32(int64_t value) {
    return (uint32_t)(int32_t)value;
}

uint8_t *machine_bytes(const Machine *machine, uint64_t at, uint64_t size) {
    return at <= machine->memory_size && size <= machine->memory_size - at ? machine->memory + at : nullptr;
}

void machine_mark_written(Machine *machine, uint64_t at, uint64_t size) {
    if (size > 0) {
        machine->dirty_low = at < machine->dirty_low ? (size_t)at : machine->dirty_low;
        machine->dirty_high = at + size > machine->dirty_high ? (size_t)(at + size) : machine->dirty_high;
    }
}

static uint64_t load(unsigned op, const uint8_t *from) {
    uint64_t value = 0;
    memcpy(&value, from, access_bytes(op));
    switch (op) {
    case OP_I32_LOAD8_S:
        return bits_of_i32((int8_t)value);
    case OP_I32_LOAD16_S:
        return bits_of_i32((int16_t)value);
    case OP_I64_LOAD8_S:
        return (uint64_t)(int64_t)(int8_t)value;
    case OP_I64_LOAD16_S:
        return (uint64_t)(int64_t)(int16_t)value;
    case OP_I64_LOAD32_S:
        return (uint64_t)(int64_t)(int32_t)value;
    default:
        return value;
    }
}

// Rounds to even on a tie, whatever the rounding mode of the thread is.
static double round_even(double value) {
    const double low = floor(value);
    const double rest = value - low;
    double result = rest > 0.5 || (rest == 0.5 && fmod(low, 2.0) != 0.0) ? low + 1.0 : low;
    // A value from -0.5 to 0 gives -0.
    result = result == 0.0 ? copysign(0.0, value) : result;
    return isfinite(value) ? result : value;
}

static double least(double a, double b) {
    if (isnan(a) || isnan(b)) {
        return (double)NAN;
    }
    return a < b || (a == b && signbit(a)) ? a : b;
}

static double most(double a, double b) {
    if (isnan(a) || isnan(b)) {
        return (double)NAN;
    }
    return a > b || (a == b && !signbit(a)) ? a : b;
}

static const double TWO_31 = 2147483648.0;
static const double TWO_32 = 4294967296.0;
static const double TWO_63 = 9223372036854775808.0;
static const double TWO_64 = 18446744073709551616.0;

// One operand.
static uint64_t unary(unsigned op, uint64_t x) {
    const uint32_t w = (uint32_t)x;
    switch (op) {
    case OP_I32_EQZ:
        return w == 0;
    case OP_I64_EQZ:
        return x == 0;
    case OP_I32_CLZ:
        return w == 0 ? 32 : (uint64_t)__builtin_clz(w);
    case OP_I32_CTZ:
        return w == 0 ? 32 : (uint64_t)__builtin_ctz(w);
    case OP_I32_POPCNT:
        return (uint64_t)__builtin_popcount(w);
    case OP_I64_CLZ:
        return x == 0 ? 64 : (uint64_t)__builtin_clzll(x);
    case OP_I64_CTZ:
        return x == 0 ? 64 : (uint64_t)__builtin_ctzll(x);
    case OP_I64_POPCNT:
        return (uint64_t)__builtin_popcountll(x);
    case OP_F32_ABS:
        return x & 0x7FFFFFFFU;
    case OP_F32_NEG:
        return x ^ 0x80000000U;
    case OP_F64_ABS:
        return x & 0x7FFFFFFFFFFFFFFFU;
    case OP_F64_NEG:
        return x ^ 0x8000000000000000U;
    case OP_F32_CEIL:
        return f32_bits(canonical_f32(ceilf(to_f32(x))));
    case OP_F32_FLOOR:
        return f32_bits(canonical_f32(floorf(to_f32(x))));
    case OP_F32_TRUNC:
        return f32_bits(canonical_f32(truncf(to_f32(x))));
    case OP_F32_NEAREST:
        return f32_bits(canonical_f32((float)round_even((double)to_f32(x))));
    case OP_F32_SQRT:
        return f32_bits(canonical_f32(sqrtf(to_f32(x))));
    case OP_F64_CEIL:
        return f64_bits(canonical_f64(ceil(f64_of_bits(x))));
    case OP_F64_FLOOR:
        return f64_bits(canonical_f64(floor(f64_of_bits(x))));
    case OP_F64_TRUNC:
        return f64_bits(canonical_f64(trunc(f64_of_bits(x))));
    case OP_F64_NEAREST:
        return f64_bits(canonical_f64(round_even(f64_of_bits(x))));
    case OP_F64_SQRT:
        return f64_bits(canonical_f64(sqrt(f64_of_bits(x))));
    case OP_I32_WRAP_I64:
    case OP_I64_EXTEND_I32_U:
        return w;
    case OP_I64_EXTEND_I32_S:
    case OP_I64_EXTEND32_S:
        return (uint64_t)(int64_t)(int32_t)w;
    case OP_I32_EXTEND8_S:
        return bits_of_i32((int8_t)w);
    case OP_I32_EXTEND16_S:
        return bits_of_i32((int16_t)w);
    case OP_I64_EXTEND8_S:
        return (uint64_t)(int64_t)(int8_t)w;
    case OP_I64_EXTEND16_S:
        return (uint64_t)(int64_t)(int16_t)w;
    case OP_F32_CONVERT_I32_S:
        return f32_bits((float)(int32_t)w);
    case OP_F32_CONVERT_I32_U:
        return f32_bits((float)w);
    case OP_F32_CONVERT_I64_S:
        return f32_bits((float)(int64_t)x);
    case OP_F32_CONVERT_I64_U:
        return f32_bits((float)x);
    case OP_F32_DEMOTE_F64:
        return f32_bits(canonical_f32((float)f64_of_bits(x)));
    case OP_F64_CONVERT_I32_S:
        return f64_bits((double)(int32_t)w);
    case OP_F64_CONVERT_I32_U:
        return f64_bits((double)w);
    case OP_F64_CONVERT_I64_S:
        return f64_bits((double)(int64_t)x);
    case OP_F64_CONVERT_I64_U:
        return f64_bits((double)x);
    case OP_F64_PROMOTE_F32:
        return f64_bits(canonical_f64((double)to_f32(x)));
    case OP_I32_TRUNC_SAT_F32_S:
        return bits_of_i32(clamp_signed((double)to_f32(x), 32));
    case OP_I32_TRUNC_SAT_F32_U:
        return clamp_unsigned((double)to_f32(x), 32);
    case OP_I32_TRUNC_SAT_F64_S:
        return bits_of_i32(clamp_signed(f64_of_bits(x), 32));
    case OP_I32_TRUNC_SAT_F64_U:
        return clamp_unsigned(f64_of_bits(x), 32);
    case OP_I64_TRUNC_SAT_F32_S:
        return (uint64_t)clamp_signed((double)to_f32(x), 64);
    case OP_I64_TRUNC_SAT_F32_U:
        return clamp_unsigned((double)to_f32(x), 64);
    case OP_I64_TRUNC_SAT_F64_S:
        return (uint64_t)clamp_signed(f64_of_bits(x), 64);
    default: // OP_I64_TRUNC_SAT_F64_U
        return clamp_unsigned(f64_of_bits(x), 64);
    }
}

static uint32_t binary_i32(unsigned op, uint32_t a, uint32_t b) {
    const int32_t x = (int32_t)a;
    const int32_t y = (int32_t)b;
    const uint32_t count = b & 31U;
    switch (op) {
    case OP_I32_EQ:
        return a == b;
    case OP_I32_NE:
        return a != b;
    case OP_I32_LT_S:
        return x < y;
    case OP_I32_LT_U:
        return a < b;
    case OP_I32_GT_S:
        return x > y;
    case OP_I32_GT_U:
        return a > b;
    case OP_I32_LE_S:
        return x <= y;
    case OP_I32_LE_U:
        return a <= b;
    case OP_I32_GE_S:
        return x >= y;
    case OP_I32_GE_U:
        return a >= b;
    case OP_I32_ADD:
        return a + b;
    case OP_I32_SUB:
        return a - b;
    case OP_I32_MUL:
        return a * b;
    case OP_I32_DIV_S:
        return (uint32_t)(x / y);
    case OP_I32_DIV_U:
        return a / b;
    case OP_I32_REM_S:
        return y == -1 ? 0 : (uint32_t)(x % y);
    case OP_I32_REM_U:
        return a % b;
    case OP_I32_AND:
        return a & b;
    case OP_I32_OR:
        return a | b;
    case OP_I32_XOR:
        return a ^ b;
    case OP_I32_SHL:
        return a << count;
    case OP_I32_SHR_S:
        return (uint32_t)shift_signed(x, count);
    case OP_I32_SHR_U:
        return a >> count;
    case OP_I32_ROTL:
        return a << count | a >> (-count & 31U);
    default: // OP_I32_ROTR
        return a >> count | a << (-count & 31U);
    }
}

static uint64_t binary_i64(unsigned op, uint64_t a, uint64_t b) {
    const int64_t x = (int64_t)a;
    const int64_t y = (int64_t)b;
    const uint64_t count = b & 63U;
    switch (op) {
    case OP_I64_EQ:
        return a == b;
    case OP_I64_NE:
        return a != b;
    case OP_I64_LT_S:
        return x < y;
    case OP_I64_LT_U:
        return a < b;
    case OP_I64_GT_S:
        return x > y;
    case OP_I64_GT_U:
        return a > b;
    case OP_I64_LE_S:
        return x <= y;
    case OP_I64_LE_U:
        return a <= b;
    case OP_I64_GE_S:
        return x >= y;
    case OP_I64_GE_U:
        return a >= b;
    case OP_I64_ADD:
        return a + b;
    case OP_I64_SUB:
        return a - b;
    case OP_I64_MUL:
        return a * b;
    case OP_I64_DIV_S:
        return (uint64_t)(x / y);
    case OP_I64_DIV_U:
        return a / b;
    case OP_I64_REM_S:
        return y == -1 ? 0 : (uint64_t)(x % y);
    case OP_I64_REM_U:
        return a % b;
    case OP_I64_AND:
        return a & b;
    case OP_I64_OR:
        return a | b;
    case OP_I64_XOR:
        return a ^ b;
    case OP_I64_SHL:
        return a << count;
    case OP_I64_SHR_S:
        return shift_signed(x, (unsigned)count);
    case OP_I64_SHR_U:
        return a >> count;
    case OP_I64_ROTL:
        return a << count | a >> (-count & 63U);
    default: // OP_I64_ROTR
        return a >> count | a << (-count & 63U);
    }
}

static uint64_t binary_f32(unsigned op, float a, float b) {
    switch (op) {
    case OP_F32_EQ:
        return a == b;
    case OP_F32_NE:
        return a != b;
    case OP_F32_LT:
        return a < b;
    case OP_F32_GT:
        return a > b;
    case OP_F32_LE:
        return a <= b;
    case OP_F32_GE:
        return a >= b;
    case OP_F32_ADD:
        return f32_bits(canonical_f32(a + b));
    case OP_F32_SUB:
        return f32_bits(canonical_f32(a - b));
    case OP_F32_MUL:
        return f32_bits(canonical_f32(a * b));
    case OP_F32_DIV:
        return f32_bits(canonical_f32(a / b));
    case OP_F32_MIN:
        return f32_bits(canonical_f32((float)least((double)a, (double)b)));
    default: // OP_F32_MAX
        return f32_bits(canonical_f32((float)most((double)a, (double)b)));
    }
}

static uint64_t binary_f64(unsigned op, double a, double b) {
    switch (op) {
    case OP_F64_EQ:
        return a == b;
    case OP_F64_NE:
        return a != b;
    case OP_F64_LT:
        return a < b;
    case OP_F64_GT:
        return a > b;
    case OP_F64_LE:
        return a <= b;
    case OP_F64_GE:
        return a >= b;
    case OP_F64_ADD:
        return f64_bits(canonical_f64(a + b));
    case OP_F64_SUB:
        return f64_bits(canonical_f64(a - b));
    case OP_F64_MUL:
        return f64_bits(canonical_f64(a * b));
    case OP_F64_DIV:
        return f64_bits(canonical_f64(a / b));
    case OP_F64_MIN:
        return f64_bits(canonical_f64(least(a, b)));
    default: // OP_F64_MAX
        return f64_bits(canonical_f64(most(a, b)));
    }
}

static bool is_binary(unsigned op) {
    return (op >= OP_I32_EQ && op <= OP_I32_GE_U) || (op >= OP_I64_EQ && op <= OP_F64_GE) ||
           (op >= OP_I32_ADD && op <= OP_I32_ROTR) || (op >= OP_I64_ADD && op <= OP_I64_ROTR) ||
           (op >= OP_F32_ADD && op <= OP_F32_MAX) || (op >= OP_F64_ADD && op <= OP_F64_MAX);
}

// The divisions that WebAssembly traps. MoA checks them in the module and sets its own fault.
static bool divides_badly(unsigned op, uint64_t a, uint64_t b) {
    if (op >= OP_I32_DIV_S && op <= OP_I32_REM_U) {
        return (uint32_t)b == 0 ||
               (op == OP_I32_DIV_S && (uint32_t)b == UINT32_MAX && (uint32_t)a == (uint32_t)INT32_MIN);
    }
    return op >= OP_I64_DIV_S && op <= OP_I64_REM_U &&
           (b == 0 || (op == OP_I64_DIV_S && b == UINT64_MAX && a == (uint64_t)INT64_MIN));
}

// The conversions that trap are true when the value has no integer.
static bool converts_badly(unsigned op, uint64_t x) {
    const bool narrow =
        op == OP_I32_TRUNC_F32_S || op == OP_I32_TRUNC_F32_U || op == OP_I64_TRUNC_F32_S || op == OP_I64_TRUNC_F32_U;
    const double value = trunc(narrow ? (double)to_f32(x) : f64_of_bits(x));
    switch (op) {
    case OP_I32_TRUNC_F32_S:
    case OP_I32_TRUNC_F64_S:
        return !(value >= -TWO_31 && value < TWO_31);
    case OP_I32_TRUNC_F32_U:
    case OP_I32_TRUNC_F64_U:
        return !(value >= 0.0 && value < TWO_32);
    case OP_I64_TRUNC_F32_S:
    case OP_I64_TRUNC_F64_S:
        return !(value >= -TWO_63 && value < TWO_63);
    default:
        return !(value >= 0.0 && value < TWO_64);
    }
}

// The clamping form of a conversion that traps.
static unsigned clamping(unsigned op) {
    return op <= OP_I32_TRUNC_F64_U ? op - OP_I32_TRUNC_F32_S + OP_I32_TRUNC_SAT_F32_S
                                    : op - OP_I64_TRUNC_F32_S + OP_I64_TRUNC_SAT_F32_S;
}

static bool is_trapping_conversion(unsigned op) {
    return (op >= OP_I32_TRUNC_F32_S && op <= OP_I32_TRUNC_F64_U) ||
           (op >= OP_I64_TRUNC_F32_S && op <= OP_I64_TRUNC_F64_U);
}

static bool numeric(unsigned op, uint64_t **top) {
    uint64_t *a = *top - 1;
    if (!is_binary(op)) {
        if (is_trapping_conversion(op)) {
            if (converts_badly(op, *a)) {
                return false;
            }
            op = clamping(op);
        }
        *a = unary(op, *a);
        return true;
    }
    const uint64_t b = *a;
    a--;
    *top = a + 1;
    if (divides_badly(op, *a, b)) {
        return false;
    }
    if ((op >= OP_I32_EQ && op <= OP_I32_GE_U) || (op >= OP_I32_ADD && op <= OP_I32_ROTR)) {
        *a = binary_i32(op, (uint32_t)*a, (uint32_t)b);
    } else if ((op >= OP_I64_EQ && op <= OP_I64_GE_U) || (op >= OP_I64_ADD && op <= OP_I64_ROTR)) {
        *a = binary_i64(op, *a, b);
    } else if ((op >= OP_F32_EQ && op <= OP_F32_GE) || (op >= OP_F32_ADD && op <= OP_F32_MAX)) {
        *a = binary_f32(op, to_f32(*a), to_f32(b));
    } else {
        *a = binary_f64(op, f64_of_bits(*a), f64_of_bits(b));
    }
    return true;
}

// Copies or fills. Each started 64 bytes cost a step beside that of the instruction.
static bool move_bytes(Machine *machine, unsigned op, const uint64_t *args) {
    const uint32_t size = (uint32_t)args[2];
    uint8_t *to = machine_bytes(machine, (uint32_t)args[0], size);
    const uint8_t *from = op == OP_MEMORY_COPY ? machine_bytes(machine, (uint32_t)args[1], size) : to;
    if (to == nullptr || from == nullptr) {
        return false;
    }
    const uint64_t cost = size / 64;
    machine->steps = machine->steps > cost ? machine->steps - cost : 0;
    machine_mark_written(machine, (uint32_t)args[0], size);
    if (op == OP_MEMORY_COPY) {
        memmove(to, from, size);
    } else {
        memset(to, (int)(args[1] & 0xFFU), size);
    }
    return true;
}

static bool access(Machine *machine, const Instruction *code, uint64_t **top) {
    const unsigned op = code->op;
    const uint32_t size = access_bytes(op);
    if (op < OP_I32_STORE) {
        const uint8_t *from = machine_bytes(machine, (uint32_t)(*top)[-1] + code->value, size);
        if (from != nullptr) {
            (*top)[-1] = load(op, from);
        }
        return from != nullptr;
    }
    const uint64_t at = (uint32_t)(*top)[-2] + code->value;
    uint8_t *to = machine_bytes(machine, at, size);
    if (to == nullptr) {
        return false;
    }
    memcpy(to, *top - 1, size);
    machine_mark_written(machine, at, size);
    *top -= 2;
    return true;
}

// The line of the innermost function that has one. Helpers of the compiler have none.
static uint32_t find_line(const Machine *machine, uint32_t depth, uint32_t at) {
    uint32_t line = module_line(machine->module, at);
    while (line == 0 && depth > 0) {
        depth--;
        line = module_line(machine->module, machine->frames[depth].at - 1);
    }
    return line;
}

FaultCode machine_run(Machine *machine, uint32_t function) {
    const Module *module = machine->module;
    const Instruction *code = module->code;
    const ModuleFunction *running = &module->functions[function];
    uint64_t *base = machine->slots;
    uint64_t *top = base + running->local_count;
    uint32_t depth = 0;
    uint32_t at = running->first;
    FaultCode fault = FAULT_NONE;
    for (uint32_t i = running->type.count; i < running->local_count; i++) {
        base[i] = 0;
    }
    machine->fault = 0;
    while (fault == FAULT_NONE) {
        if (machine->steps == 0) {
            fault = FAULT_FUEL;
            break;
        }
        machine->steps--;
        const Instruction *now = &code[at++];
        switch (now->op) {
        case OP_UNREACHABLE:
            fault = machine->fault >= FAULT_FUEL && machine->fault <= FAULT_DIVISION ? (FaultCode)machine->fault
                                                                                     : FAULT_MODULE;
            break;
        case OP_JUMP_IF:
            if ((uint32_t)*--top == 0) {
                break;
            }
            [[fallthrough]];
        case OP_JUMP:
            if (now->drop > 0) {
                if (now->keep > 0) {
                    top[-1 - (ptrdiff_t)now->drop] = top[-1];
                }
                top -= now->drop;
            }
            at = (uint32_t)now->value;
            break;
        case OP_JUMP_UNLESS:
            if ((uint32_t)*--top == 0) {
                at = (uint32_t)now->value;
            }
            break;
        case OP_RETURN:
            if (now->keep > 0) {
                base[0] = top[-1];
            }
            if (depth == 0) {
                return FAULT_NONE;
            }
            top = base + now->keep;
            depth--;
            at = machine->frames[depth].at;
            base = machine->slots + machine->frames[depth].base;
            break;
        case OP_CALL:
            running = &module->functions[now->value];
            machine->frames[depth++] = (Frame){at, (uint32_t)(base - machine->slots)};
            base = top - running->type.count;
            top = base + running->local_count;
            for (uint32_t i = running->type.count; i < running->local_count; i++) {
                base[i] = 0;
            }
            at = running->first;
            break;
        case OP_CALL_HOST: {
            const HostFunction *host = module->imports[now->value];
            uint32_t count = host->param_count + (type_is_compound(host->result) ? 1 : 0);
            for (uint32_t i = 0; i < host->param_count; i++) {
                count += host->params[i].type->kind == TYPE_STR;
            }
            top -= count;
            fault = machine->call(machine, (uint32_t)now->value, top);
            top += host->result->kind != TYPE_NONE && !type_is_compound(host->result);
            break;
        }
        case OP_DROP:
            top--;
            break;
        case OP_SELECT:
            top -= 2;
            top[-1] = (uint32_t)top[1] != 0 ? top[-1] : top[0];
            break;
        case OP_LOCAL_GET:
            *top++ = base[now->value];
            break;
        case OP_LOCAL_SET:
            base[now->value] = *--top;
            break;
        case OP_LOCAL_TEE:
            base[now->value] = top[-1];
            break;
        case OP_GLOBAL_GET:
            *top++ = now->value == GLOBAL_FUEL ? (uint64_t)machine->fuel : (uint32_t)machine->fault;
            break;
        case OP_GLOBAL_SET:
            top--;
            if (now->value == GLOBAL_FUEL) {
                machine->fuel = (int64_t)*top;
            } else {
                machine->fault = (int32_t)(uint32_t)*top;
            }
            break;
        case OP_I32_CONST:
        case OP_I64_CONST:
        case OP_F32_CONST:
        case OP_F64_CONST:
            *top++ = now->value;
            break;
        case OP_MEMORY_COPY:
        case OP_MEMORY_FILL:
            top -= 3;
            fault = move_bytes(machine, now->op, top) ? FAULT_NONE : FAULT_MODULE;
            break;
        default:
            if (now->op <= OP_I64_STORE32) {
                fault = access(machine, now, &top) ? FAULT_NONE : FAULT_MODULE;
            } else {
                fault = numeric(now->op, &top) ? FAULT_NONE : FAULT_MODULE;
            }
            break;
        }
    }
    machine->line = find_line(machine, depth, at == 0 ? 0 : at - 1);
    return fault;
}
