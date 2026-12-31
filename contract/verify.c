// The validation algorithm of the WebAssembly specification for the instructions MoA modules use.
#include "verify.h"

#include <string.h>

enum { BAD_MODULE = 5005, MAX_LOCALS = 4096, MAX_SLOTS = 1 << 17, MAX_CALLS = 1024 };

typedef struct {
    unsigned kind; // OP_BLOCK, OP_LOOP, OP_IF, OP_ELSE, or OP_END for the whole function
    WasmType result;
    uint32_t height;    // operands below the block
    bool dead;          // the rest of the block cannot run
    uint32_t start;     // where a loop begins
    uint32_t jumps;     // the last jump to the end of the block plus 1. Each one names the one before
    uint32_t otherwise; // the jump of an if that skips its first part, plus 1
} Block;

typedef struct {
    Verifier *common;
    Reader in;
    const uint8_t *begin;
    uint32_t offset; // of begin in the file
    uint32_t at;     // of the instruction that is read, in the file
    ModuleFunction *function;
    WasmType *locals;
    WasmType *stack;
    uint32_t height;
    Block *blocks;
    uint32_t depth;
} Body;

static bool fail(const Body *body, const char *what) {
    return problem_set(body->common->why, BAD_MODULE, "the module is refused at byte %u: %s", body->at, what);
}

static uint32_t emit(Body *body, unsigned op, uint64_t value) {
    Verifier *common = body->common;
    if (common->code_count == common->code_room) {
        const uint32_t room = 2 * common->code_room + 256;
        Instruction *code = arena_take(common->arena, room, sizeof *code);
        uint32_t *offsets = arena_take(common->arena, room, sizeof *offsets);
        if (common->code_count > 0) {
            memcpy(code, common->code, common->code_count * sizeof *code);
            memcpy(offsets, common->offsets, common->code_count * sizeof *offsets);
        }
        common->code = code;
        common->offsets = offsets;
        common->code_room = room;
    }
    common->code[common->code_count] = (Instruction){.op = (uint16_t)op, .value = value};
    common->offsets[common->code_count] = body->at;
    return common->code_count++;
}

static void push(Body *body, WasmType type) {
    if (type == WASM_NONE) {
        return;
    }
    body->stack[body->height++] = type;
    if (body->height > body->function->max_stack) {
        body->function->max_stack = body->height;
    }
}

// Takes an operand of a type, or of any type when wanted is WASM_NONE. In code that cannot run
// the stack gives every type.
static bool pop(Body *body, WasmType wanted, WasmType *out) {
    const Block *block = &body->blocks[body->depth - 1];
    WasmType found = WASM_NONE;
    if (body->height > block->height) {
        found = body->stack[--body->height];
    } else if (!block->dead) {
        return fail(body, "an operand is missing");
    }
    if (found != WASM_NONE && wanted != WASM_NONE && found != wanted) {
        return fail(body, "an operand has a wrong type");
    }
    if (out != nullptr) {
        *out = found != WASM_NONE ? found : wanted;
    }
    return true;
}

static bool pop_result(Body *body, WasmType type) {
    return type == WASM_NONE || pop(body, type, nullptr);
}

static void die(Body *body) {
    Block *block = &body->blocks[body->depth - 1];
    block->dead = true;
    body->height = block->height;
}

static void open_block(Body *body, unsigned kind, WasmType result) {
    body->blocks[body->depth++] =
        (Block){.kind = kind, .result = result, .height = body->height, .start = body->common->code_count};
}

static bool read_block_type(Body *body, WasmType *out) {
    const unsigned type = read_byte(&body->in);
    if (type == WASM_EMPTY) {
        *out = WASM_NONE;
        return true;
    }
    *out = (WasmType)type;
    return (type >= WASM_F64 && type <= WASM_I32) || fail(body, "a block has parameters or more than one result");
}

static void resolve(const Body *body, uint32_t jumps) {
    while (jumps != 0) {
        Instruction *jump = &body->common->code[jumps - 1];
        jumps = (uint32_t)jump->value;
        jump->value = body->common->code_count;
    }
}

static bool close_part(Body *body) {
    const Block *block = &body->blocks[body->depth - 1];
    if (!pop_result(body, block->result)) {
        return false;
    }
    return body->height == block->height || fail(body, "a block leaves operands behind");
}

static bool read_else(Body *body) {
    Block *block = &body->blocks[body->depth - 1];
    if (block->kind != OP_IF) {
        return fail(body, "an else stands outside an if");
    }
    if (!close_part(body)) {
        return false;
    }
    const uint32_t jump = emit(body, OP_JUMP, block->jumps);
    body->common->code[jump].keep = block->result != WASM_NONE;
    block->jumps = jump + 1;
    resolve(body, block->otherwise);
    block->otherwise = 0;
    block->kind = OP_ELSE;
    block->dead = false;
    return true;
}

static bool read_end(Body *body) {
    const Block block = body->blocks[body->depth - 1];
    if (!close_part(body)) {
        return false;
    }
    if (block.kind == OP_IF && block.result != WASM_NONE) {
        return fail(body, "an if with a result has no else");
    }
    resolve(body, block.otherwise);
    resolve(body, block.jumps);
    body->depth--;
    push(body, block.result);
    if (block.kind == OP_END) {
        const uint32_t end = emit(body, OP_RETURN, 0);
        body->common->code[end].keep = block.result != WASM_NONE;
        return body->in.at == body->in.end || fail(body, "bytes follow the end of a function");
    }
    return true;
}

static bool read_branch(Body *body, bool conditional) {
    const uint32_t label = read_u32(&body->in);
    if (body->in.failed || label >= body->depth) {
        return fail(body, "a branch leaves the function");
    }
    if (conditional && !pop(body, WASM_I32, nullptr)) {
        return false;
    }
    Block *target = &body->blocks[body->depth - 1 - label];
    const WasmType carried = target->kind == OP_LOOP ? WASM_NONE : target->result;
    if (!pop_result(body, carried)) {
        return false;
    }
    const uint32_t jump = emit(body, conditional ? OP_JUMP_IF : OP_JUMP, target->start);
    body->common->code[jump].keep = carried != WASM_NONE;
    body->common->code[jump].drop = body->height > target->height ? body->height - target->height : 0;
    if (target->kind != OP_LOOP) {
        body->common->code[jump].value = target->jumps;
        target->jumps = jump + 1;
    }
    push(body, carried);
    if (!conditional) {
        die(body);
    }
    return true;
}

static bool read_call(Body *body) {
    const Module *module = body->common->module;
    const uint32_t index = read_u32(&body->in);
    if (body->in.failed || index >= module->import_count + module->function_count) {
        return fail(body, "a call names no function");
    }
    WasmSignature type = {};
    if (index < module->import_count) {
        type = body->common->import_types[index];
        (void)emit(body, OP_CALL_HOST, index);
    } else {
        type = body->common->functions[index - module->import_count].type;
        (void)emit(body, OP_CALL, index - module->import_count);
    }
    for (uint32_t i = type.count; i > 0; i--) {
        if (!pop(body, type.params[i - 1], nullptr)) {
            return false;
        }
    }
    push(body, type.result);
    return true;
}

static bool read_variable(Body *body, unsigned op) {
    const uint32_t index = read_u32(&body->in);
    WasmType type = WASM_NONE;
    if (op == OP_GLOBAL_GET || op == OP_GLOBAL_SET) {
        type = index == GLOBAL_FUEL ? WASM_I64 : WASM_I32;
        if (index > GLOBAL_FAULT) {
            return fail(body, "a global does not exist");
        }
    } else {
        if (body->in.failed || index >= body->function->local_count) {
            return fail(body, "a local does not exist");
        }
        type = body->locals[index];
    }
    (void)emit(body, op, index);
    if ((op == OP_LOCAL_SET || op == OP_LOCAL_TEE || op == OP_GLOBAL_SET) && !pop(body, type, nullptr)) {
        return false;
    }
    if (op != OP_LOCAL_SET && op != OP_GLOBAL_SET) {
        push(body, type);
    }
    return true;
}

static bool read_constant(Body *body, unsigned op) {
    static const WasmType TYPES[] = {WASM_I32, WASM_I64, WASM_F32, WASM_F64};
    uint64_t value = 0;
    if (op == OP_I32_CONST) {
        value = (uint32_t)read_signed(&body->in, 32);
    } else if (op == OP_I64_CONST) {
        value = (uint64_t)read_signed(&body->in, 64);
    } else {
        value = read_fixed(&body->in, op == OP_F32_CONST ? 4 : 8);
    }
    (void)emit(body, op, value);
    push(body, TYPES[op - OP_I32_CONST]);
    return true;
}

static bool read_select(Body *body) {
    WasmType second = WASM_NONE;
    WasmType first = WASM_NONE;
    if (!pop(body, WASM_I32, nullptr) || !pop(body, WASM_NONE, &second) || !pop(body, second, &first)) {
        return false;
    }
    (void)emit(body, OP_SELECT, 0);
    // Code that cannot run may leave the type open. Any type then fits what follows.
    push(body, first != WASM_NONE ? first : WASM_I32);
    return true;
}

uint32_t access_bytes(unsigned op) {
    switch (op) {
    case OP_I32_LOAD8_S:
    case OP_I32_LOAD8_U:
    case OP_I64_LOAD8_S:
    case OP_I64_LOAD8_U:
    case OP_I32_STORE8:
    case OP_I64_STORE8:
        return 1;
    case OP_I32_LOAD16_S:
    case OP_I32_LOAD16_U:
    case OP_I64_LOAD16_S:
    case OP_I64_LOAD16_U:
    case OP_I32_STORE16:
    case OP_I64_STORE16:
        return 2;
    case OP_I64_LOAD:
    case OP_F64_LOAD:
    case OP_I64_STORE:
    case OP_F64_STORE:
        return 8;
    default:
        return 4;
    }
}

static WasmType access_type(unsigned op) {
    if (op == OP_F32_LOAD || op == OP_F32_STORE) {
        return WASM_F32;
    }
    if (op == OP_F64_LOAD || op == OP_F64_STORE) {
        return WASM_F64;
    }
    const bool wide = op == OP_I64_LOAD || op == OP_I64_STORE || (op >= OP_I64_LOAD8_S && op <= OP_I64_LOAD32_U) ||
                      op >= OP_I64_STORE8;
    return wide ? WASM_I64 : WASM_I32;
}

static bool read_access(Body *body, unsigned op) {
    const uint32_t align = read_u32(&body->in);
    const uint32_t offset = read_u32(&body->in);
    if (body->in.failed || align > 3 || 1U << align > access_bytes(op)) {
        return fail(body, "an access has a wrong alignment");
    }
    const WasmType type = access_type(op);
    (void)emit(body, op, offset);
    if (op >= OP_I32_STORE) {
        return pop(body, type, nullptr) && pop(body, WASM_I32, nullptr);
    }
    if (!pop(body, WASM_I32, nullptr)) {
        return false;
    }
    push(body, type);
    return true;
}

// Which operands and result the numeric instructions have. Copysign and the reinterpretations are
// absent, since they show the bits of a NaN.
static bool read_numeric(Body *body, unsigned op) {
    static const struct {
        uint16_t first;
        uint16_t last;
        uint8_t operands;
        WasmType in;
        WasmType out;
    } SHAPES[] = {
        {OP_I32_EQZ, OP_I32_EQZ, 1, WASM_I32, WASM_I32},
        {OP_I32_EQ, OP_I32_GE_U, 2, WASM_I32, WASM_I32},
        {OP_I64_EQZ, OP_I64_EQZ, 1, WASM_I64, WASM_I32},
        {OP_I64_EQ, OP_I64_GE_U, 2, WASM_I64, WASM_I32},
        {OP_F32_EQ, OP_F32_GE, 2, WASM_F32, WASM_I32},
        {OP_F64_EQ, OP_F64_GE, 2, WASM_F64, WASM_I32},
        {OP_I32_CLZ, OP_I32_POPCNT, 1, WASM_I32, WASM_I32},
        {OP_I32_ADD, OP_I32_ROTR, 2, WASM_I32, WASM_I32},
        {OP_I64_CLZ, OP_I64_POPCNT, 1, WASM_I64, WASM_I64},
        {OP_I64_ADD, OP_I64_ROTR, 2, WASM_I64, WASM_I64},
        {OP_F32_ABS, OP_F32_SQRT, 1, WASM_F32, WASM_F32},
        {OP_F32_ADD, OP_F32_MAX, 2, WASM_F32, WASM_F32},
        {OP_F64_ABS, OP_F64_SQRT, 1, WASM_F64, WASM_F64},
        {OP_F64_ADD, OP_F64_MAX, 2, WASM_F64, WASM_F64},
        {OP_I32_WRAP_I64, OP_I32_WRAP_I64, 1, WASM_I64, WASM_I32},
        {OP_I32_TRUNC_F32_S, OP_I32_TRUNC_F32_U, 1, WASM_F32, WASM_I32},
        {OP_I32_TRUNC_F64_S, OP_I32_TRUNC_F64_U, 1, WASM_F64, WASM_I32},
        {OP_I64_EXTEND_I32_S, OP_I64_EXTEND_I32_U, 1, WASM_I32, WASM_I64},
        {OP_I64_TRUNC_F32_S, OP_I64_TRUNC_F32_U, 1, WASM_F32, WASM_I64},
        {OP_I64_TRUNC_F64_S, OP_I64_TRUNC_F64_U, 1, WASM_F64, WASM_I64},
        {OP_F32_CONVERT_I32_S, OP_F32_CONVERT_I32_U, 1, WASM_I32, WASM_F32},
        {OP_F32_CONVERT_I64_S, OP_F32_CONVERT_I64_U, 1, WASM_I64, WASM_F32},
        {OP_F32_DEMOTE_F64, OP_F32_DEMOTE_F64, 1, WASM_F64, WASM_F32},
        {OP_F64_CONVERT_I32_S, OP_F64_CONVERT_I32_U, 1, WASM_I32, WASM_F64},
        {OP_F64_CONVERT_I64_S, OP_F64_CONVERT_I64_U, 1, WASM_I64, WASM_F64},
        {OP_F64_PROMOTE_F32, OP_F64_PROMOTE_F32, 1, WASM_F32, WASM_F64},
        {OP_I32_EXTEND8_S, OP_I32_EXTEND16_S, 1, WASM_I32, WASM_I32},
        {OP_I64_EXTEND8_S, OP_I64_EXTEND32_S, 1, WASM_I64, WASM_I64},
        {OP_I32_TRUNC_SAT_F32_S, OP_I32_TRUNC_SAT_F32_U, 1, WASM_F32, WASM_I32},
        {OP_I32_TRUNC_SAT_F64_S, OP_I32_TRUNC_SAT_F64_U, 1, WASM_F64, WASM_I32},
        {OP_I64_TRUNC_SAT_F32_S, OP_I64_TRUNC_SAT_F32_U, 1, WASM_F32, WASM_I64},
        {OP_I64_TRUNC_SAT_F64_S, OP_I64_TRUNC_SAT_F64_U, 1, WASM_F64, WASM_I64},
        {OP_MEMORY_COPY, OP_MEMORY_FILL, 3, WASM_I32, WASM_NONE},
    };
    for (size_t i = 0; i < sizeof SHAPES / sizeof *SHAPES; i++) {
        if (op < SHAPES[i].first || op > SHAPES[i].last) {
            continue;
        }
        if (op >= OP_MEMORY_COPY) {
            const bool zero = read_byte(&body->in) == 0 && (op == OP_MEMORY_FILL || read_byte(&body->in) == 0);
            if (!zero) {
                return fail(body, "an instruction names a second memory");
            }
        }
        for (unsigned j = 0; j < SHAPES[i].operands; j++) {
            if (!pop(body, SHAPES[i].in, nullptr)) {
                return false;
            }
        }
        (void)emit(body, op, 0);
        push(body, SHAPES[i].out);
        return true;
    }
    return problem_set(body->common->why, BAD_MODULE, "the module is refused at byte %u: MoA has no instruction 0x%X",
                       body->at, op);
}

static bool read_instruction(Body *body) {
    unsigned op = read_byte(&body->in);
    if (op == 0xFC) {
        const uint32_t number = read_u32(&body->in);
        op = 0x100 + (number < 0x100 ? number : 0xFF);
    }
    WasmType type = WASM_NONE;
    switch (op) {
    case OP_UNREACHABLE:
        (void)emit(body, op, 0);
        die(body);
        return true;
    case OP_NOP:
        return true;
    case OP_BLOCK:
    case OP_LOOP:
        if (!read_block_type(body, &type)) {
            return false;
        }
        open_block(body, op, type);
        return true;
    case OP_IF: {
        if (!read_block_type(body, &type) || !pop(body, WASM_I32, nullptr)) {
            return false;
        }
        const uint32_t jump = emit(body, OP_JUMP_UNLESS, 0);
        open_block(body, op, type);
        body->blocks[body->depth - 1].otherwise = jump + 1;
        return true;
    }
    case OP_ELSE:
        return read_else(body);
    case OP_END:
        return read_end(body);
    case OP_BR:
    case OP_BR_IF:
        return read_branch(body, op == OP_BR_IF);
    case OP_RETURN: {
        const WasmType result = body->function->type.result;
        if (!pop_result(body, result)) {
            return false;
        }
        const uint32_t jump = emit(body, OP_RETURN, 0);
        body->common->code[jump].keep = result != WASM_NONE;
        die(body);
        return true;
    }
    case OP_CALL:
        return read_call(body);
    case OP_DROP:
        (void)emit(body, op, 0);
        return pop(body, WASM_NONE, nullptr);
    case OP_SELECT:
        return read_select(body);
    default:
        break;
    }
    if (op >= OP_LOCAL_GET && op <= OP_GLOBAL_SET) {
        return read_variable(body, op);
    }
    if (op >= OP_I32_LOAD && op <= OP_I64_STORE32) {
        return read_access(body, op);
    }
    if (op >= OP_I32_CONST && op <= OP_F64_CONST) {
        return read_constant(body, op);
    }
    return read_numeric(body, op);
}

static bool read_locals(Body *body) {
    ModuleFunction *function = body->function;
    for (uint32_t i = 0; i < function->type.count; i++) {
        body->locals[i] = function->type.params[i];
    }
    function->local_count = function->type.count;
    const uint32_t groups = read_count(&body->in);
    for (uint32_t i = 0; i < groups; i++) {
        const uint32_t count = read_u32(&body->in);
        const unsigned type = read_byte(&body->in);
        if (body->in.failed || type < WASM_F64 || type > WASM_I32 || count > MAX_LOCALS - function->local_count) {
            return fail(body, "it has more than 4096 locals or one of a wrong type");
        }
        for (uint32_t j = 0; j < count; j++) {
            body->locals[function->local_count++] = (WasmType)type;
        }
    }
    return true;
}

bool verify_function(Verifier *in, Reader reader, uint32_t offset, uint32_t index) {
    // The types and blocks of a body die with it. No instruction adds more than one of each.
    Arena scratch = {};
    const size_t room = (size_t)(reader.end - reader.at) + 2;
    Body body = {
        .common = in,
        .in = reader,
        .begin = reader.at,
        .offset = offset,
        .at = offset,
        .function = &in->functions[index],
        .locals = arena_take(&scratch, MAX_LOCALS, sizeof(WasmType)),
        .stack = arena_take(&scratch, room, sizeof(WasmType)),
        .blocks = arena_take(&scratch, room, sizeof(Block)),
    };
    body.function->first = in->code_count;
    bool valid = read_locals(&body);
    open_block(&body, OP_END, body.function->type.result);
    while (valid && body.depth > 0) {
        body.at = body.offset + (uint32_t)(body.in.at - body.begin);
        valid = read_instruction(&body);
        if (body.in.failed) {
            valid = fail(&body, "a function body is malformed or cut off");
        }
    }
    body.function->end = in->code_count;
    arena_free(&scratch);
    return valid;
}

typedef struct {
    Verifier *common;
    uint8_t *marks; // 1 while a function is open and 2 when it is measured
    uint32_t depth;
} CallWalk;

static bool walk_calls(CallWalk *walk, uint32_t index) {
    ModuleFunction *function = &walk->common->functions[index];
    if (walk->marks[index] == 2) {
        return true;
    }
    if (walk->marks[index] == 1 || walk->depth == MAX_CALLS) {
        return problem_set(walk->common->why, BAD_MODULE, "the module is refused: it calls itself or nests too deep");
    }
    walk->marks[index] = 1;
    walk->depth++;
    uint32_t slots = 0;
    uint32_t calls = 0;
    for (uint32_t i = function->first; i < function->end; i++) {
        if (walk->common->code[i].op != OP_CALL) {
            continue;
        }
        const uint32_t target = (uint32_t)walk->common->code[i].value;
        if (!walk_calls(walk, target)) {
            return false;
        }
        const ModuleFunction *called = &walk->common->functions[target];
        slots = called->slots > slots ? called->slots : slots;
        calls = called->calls > calls ? called->calls : calls;
    }
    walk->depth--;
    walk->marks[index] = 2;
    function->slots = slots + function->local_count + function->max_stack;
    function->calls = calls + 1;
    return function->slots <= MAX_SLOTS ||
           problem_set(walk->common->why, BAD_MODULE, "the module is refused: its calls need too much stack");
}

bool verify_calls(Verifier *in) {
    Module *module = in->module;
    CallWalk walk = {.common = in, .marks = arena_take(in->arena, (size_t)module->function_count + 1, 1)};
    for (uint32_t i = 0; i < module->function_count; i++) {
        if (!walk_calls(&walk, i)) {
            return false;
        }
        module->slots = module->functions[i].slots > module->slots ? module->functions[i].slots : module->slots;
        module->calls = module->functions[i].calls > module->calls ? module->functions[i].calls : module->calls;
    }
    return true;
}
