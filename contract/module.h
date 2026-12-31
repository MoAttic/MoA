// The WebAssembly module that the compiler writes and the runtime loads.
// docs/specification/MoaModule.md defines its sections and the instructions it may use.
#ifndef MOA_CONTRACT_MODULE_H
#define MOA_CONTRACT_MODULE_H

#include "table.h"

enum {
    OP_UNREACHABLE = 0x00,
    OP_NOP = 0x01,
    OP_BLOCK = 0x02,
    OP_LOOP = 0x03,
    OP_IF = 0x04,
    OP_ELSE = 0x05,
    OP_END = 0x0B,
    OP_BR = 0x0C,
    OP_BR_IF = 0x0D,
    OP_RETURN = 0x0F,
    OP_CALL = 0x10,
    OP_DROP = 0x1A,
    OP_SELECT = 0x1B,
    OP_LOCAL_GET = 0x20,
    OP_LOCAL_SET = 0x21,
    OP_LOCAL_TEE = 0x22,
    OP_GLOBAL_GET = 0x23,
    OP_GLOBAL_SET = 0x24,
    OP_I32_LOAD = 0x28,
    OP_I64_LOAD = 0x29,
    OP_F32_LOAD = 0x2A,
    OP_F64_LOAD = 0x2B,
    OP_I32_LOAD8_S = 0x2C,
    OP_I32_LOAD8_U = 0x2D,
    OP_I32_LOAD16_S = 0x2E,
    OP_I32_LOAD16_U = 0x2F,
    OP_I64_LOAD8_S = 0x30,
    OP_I64_LOAD8_U = 0x31,
    OP_I64_LOAD16_S = 0x32,
    OP_I64_LOAD16_U = 0x33,
    OP_I64_LOAD32_S = 0x34,
    OP_I64_LOAD32_U = 0x35,
    OP_I32_STORE = 0x36,
    OP_I64_STORE = 0x37,
    OP_F32_STORE = 0x38,
    OP_F64_STORE = 0x39,
    OP_I32_STORE8 = 0x3A,
    OP_I32_STORE16 = 0x3B,
    OP_I64_STORE8 = 0x3C,
    OP_I64_STORE16 = 0x3D,
    OP_I64_STORE32 = 0x3E,
    OP_I32_CONST = 0x41,
    OP_I64_CONST = 0x42,
    OP_F32_CONST = 0x43,
    OP_F64_CONST = 0x44,
    // The numeric instructions from 0x45 to 0xC4 have the numbers of the WebAssembly specification.
    OP_I32_EQZ = 0x45,
    OP_I32_EQ = 0x46,
    OP_I32_NE = 0x47,
    OP_I32_LT_S = 0x48,
    OP_I32_LT_U = 0x49,
    OP_I32_GT_S = 0x4A,
    OP_I32_GT_U = 0x4B,
    OP_I32_LE_S = 0x4C,
    OP_I32_LE_U = 0x4D,
    OP_I32_GE_S = 0x4E,
    OP_I32_GE_U = 0x4F,
    OP_I64_EQZ = 0x50,
    OP_I64_EQ = 0x51,
    OP_I64_NE = 0x52,
    OP_I64_LT_S = 0x53,
    OP_I64_LT_U = 0x54,
    OP_I64_GT_S = 0x55,
    OP_I64_GT_U = 0x56,
    OP_I64_LE_S = 0x57,
    OP_I64_LE_U = 0x58,
    OP_I64_GE_S = 0x59,
    OP_I64_GE_U = 0x5A,
    OP_F32_EQ = 0x5B,
    OP_F32_NE = 0x5C,
    OP_F32_LT = 0x5D,
    OP_F32_GT = 0x5E,
    OP_F32_LE = 0x5F,
    OP_F32_GE = 0x60,
    OP_F64_EQ = 0x61,
    OP_F64_NE = 0x62,
    OP_F64_LT = 0x63,
    OP_F64_GT = 0x64,
    OP_F64_LE = 0x65,
    OP_F64_GE = 0x66,
    OP_I32_CLZ = 0x67,
    OP_I32_CTZ = 0x68,
    OP_I32_POPCNT = 0x69,
    OP_I32_ADD = 0x6A,
    OP_I32_SUB = 0x6B,
    OP_I32_MUL = 0x6C,
    OP_I32_DIV_S = 0x6D,
    OP_I32_DIV_U = 0x6E,
    OP_I32_REM_S = 0x6F,
    OP_I32_REM_U = 0x70,
    OP_I32_AND = 0x71,
    OP_I32_OR = 0x72,
    OP_I32_XOR = 0x73,
    OP_I32_SHL = 0x74,
    OP_I32_SHR_S = 0x75,
    OP_I32_SHR_U = 0x76,
    OP_I32_ROTL = 0x77,
    OP_I32_ROTR = 0x78,
    OP_I64_CLZ = 0x79,
    OP_I64_CTZ = 0x7A,
    OP_I64_POPCNT = 0x7B,
    OP_I64_ADD = 0x7C,
    OP_I64_SUB = 0x7D,
    OP_I64_MUL = 0x7E,
    OP_I64_DIV_S = 0x7F,
    OP_I64_DIV_U = 0x80,
    OP_I64_REM_S = 0x81,
    OP_I64_REM_U = 0x82,
    OP_I64_AND = 0x83,
    OP_I64_OR = 0x84,
    OP_I64_XOR = 0x85,
    OP_I64_SHL = 0x86,
    OP_I64_SHR_S = 0x87,
    OP_I64_SHR_U = 0x88,
    OP_I64_ROTL = 0x89,
    OP_I64_ROTR = 0x8A,
    OP_F32_ABS = 0x8B,
    OP_F32_NEG = 0x8C,
    OP_F32_CEIL = 0x8D,
    OP_F32_FLOOR = 0x8E,
    OP_F32_TRUNC = 0x8F,
    OP_F32_NEAREST = 0x90,
    OP_F32_SQRT = 0x91,
    OP_F32_ADD = 0x92,
    OP_F32_SUB = 0x93,
    OP_F32_MUL = 0x94,
    OP_F32_DIV = 0x95,
    OP_F32_MIN = 0x96,
    OP_F32_MAX = 0x97,
    OP_F64_ABS = 0x99,
    OP_F64_NEG = 0x9A,
    OP_F64_CEIL = 0x9B,
    OP_F64_FLOOR = 0x9C,
    OP_F64_TRUNC = 0x9D,
    OP_F64_NEAREST = 0x9E,
    OP_F64_SQRT = 0x9F,
    OP_F64_ADD = 0xA0,
    OP_F64_SUB = 0xA1,
    OP_F64_MUL = 0xA2,
    OP_F64_DIV = 0xA3,
    OP_F64_MIN = 0xA4,
    OP_F64_MAX = 0xA5,
    OP_I32_WRAP_I64 = 0xA7,
    OP_I32_TRUNC_F32_S = 0xA8,
    OP_I32_TRUNC_F32_U = 0xA9,
    OP_I32_TRUNC_F64_S = 0xAA,
    OP_I32_TRUNC_F64_U = 0xAB,
    OP_I64_EXTEND_I32_S = 0xAC,
    OP_I64_EXTEND_I32_U = 0xAD,
    OP_I64_TRUNC_F32_S = 0xAE,
    OP_I64_TRUNC_F32_U = 0xAF,
    OP_I64_TRUNC_F64_S = 0xB0,
    OP_I64_TRUNC_F64_U = 0xB1,
    OP_F32_CONVERT_I32_S = 0xB2,
    OP_F32_CONVERT_I32_U = 0xB3,
    OP_F32_CONVERT_I64_S = 0xB4,
    OP_F32_CONVERT_I64_U = 0xB5,
    OP_F32_DEMOTE_F64 = 0xB6,
    OP_F64_CONVERT_I32_S = 0xB7,
    OP_F64_CONVERT_I32_U = 0xB8,
    OP_F64_CONVERT_I64_S = 0xB9,
    OP_F64_CONVERT_I64_U = 0xBA,
    OP_F64_PROMOTE_F32 = 0xBB,
    OP_I32_EXTEND8_S = 0xC0,
    OP_I32_EXTEND16_S = 0xC1,
    OP_I64_EXTEND8_S = 0xC2,
    OP_I64_EXTEND16_S = 0xC3,
    OP_I64_EXTEND32_S = 0xC4,
    // The byte 0xFC and a number stand before these. Here they count from 0x100.
    OP_I32_TRUNC_SAT_F32_S = 0x100,
    OP_I32_TRUNC_SAT_F32_U = 0x101,
    OP_I32_TRUNC_SAT_F64_S = 0x102,
    OP_I32_TRUNC_SAT_F64_U = 0x103,
    OP_I64_TRUNC_SAT_F32_S = 0x104,
    OP_I64_TRUNC_SAT_F32_U = 0x105,
    OP_I64_TRUNC_SAT_F64_S = 0x106,
    OP_I64_TRUNC_SAT_F64_U = 0x107,
    OP_MEMORY_COPY = 0x10A,
    OP_MEMORY_FILL = 0x10B,
    // The verifier turns the structured instructions into these. They never stand in a file.
    OP_JUMP = 0x200,
    OP_JUMP_IF = 0x201,
    OP_JUMP_UNLESS = 0x202,
    OP_CALL_HOST = 0x203,
};

enum { WASM_PAGE_BYTES = 65536, GLOBAL_FUEL = 0, GLOBAL_FAULT = 1 };

typedef enum {
    FAULT_NONE = 0,
    FAULT_FUEL = 6001,
    FAULT_INDEX = 6002,
    FAULT_DIVISION = 6003,
    FAULT_COMMANDS = 6004,
    FAULT_HOST = 6005,
    FAULT_MODULE = 6006,
} FaultCode;

// The bytes that a load or a store reaches.
[[nodiscard]] uint32_t access_bytes(unsigned op);

typedef struct {
    Text module; // with its version
    Text event;
} LayoutHandler;

typedef struct {
    const TypeField *params; // laid out as the fields of a struct
    uint32_t count;
    uint32_t size;
    const uint32_t *assigned; // the state fields that it assigns on every path, by index and rising
    uint32_t assigned_count;
} LayoutMigration;

typedef struct {
    Text name;
    const TypeField *fields;
    uint32_t field_count;
    uint32_t size;
    const uint8_t *initial; // the state of a new entity
    const LayoutHandler *handlers;
    uint32_t handler_count;
    const LayoutMigration *migrations;
    uint32_t migration_count;
    uint32_t first_migration; // how many blocks the entities before it have, set by layout_read
} LayoutEntity;

typedef struct {
    uint32_t record_at; // where the host puts the state before a handler
    uint32_t stack_at;
    uint32_t stack_bytes;
    const Type *const *types; // the enums and structs, each after those it uses
    uint32_t type_count;
    const LayoutEntity *entities;
    uint32_t entity_count;
    uint32_t migration_count; // of all entities, set by layout_read
} Layout;

typedef struct {
    uint32_t offset; // of an instruction in the file
    uint32_t line;
} LineEntry;

void layout_write(Bytes *out, const Layout *layout);
void imports_write(Bytes *out, const Layout *layout, const HostFunction *const *imports, uint32_t count);
void lines_write(Bytes *out, const LineEntry *lines, size_t count);

[[nodiscard]] bool layout_read(Arena *arena, Reader in, Layout *out, Problem *why);

typedef struct {
    uint16_t op;
    uint16_t keep;  // values a jump carries along
    uint32_t drop;  // values a jump removes below them
    uint64_t value; // the constant, index, memory offset or target
} Instruction;

typedef struct {
    WasmSignature type;
    uint32_t first; // its first instruction
    uint32_t end;
    uint32_t local_count; // with the parameters
    uint32_t max_stack;   // operands
    uint32_t slots;       // locals and operands, with those of the deepest call
    uint32_t calls;       // the deepest chain of calls, with this one
} ModuleFunction;

typedef struct {
    uint32_t at;
    uint32_t size;
    const uint8_t *bytes;
} DataSegment;

typedef struct {
    const HostFunction *const *imports;
    uint32_t import_count;
    const ModuleFunction *functions;
    uint32_t function_count;
    const Instruction *code;
    const uint32_t *offsets; // of each instruction in the file
    uint32_t code_count;
    uint32_t pages;
    const DataSegment *data;
    uint32_t data_count;
    Layout layout;
    const LineEntry *lines;
    uint32_t line_count;
    const uint32_t *handlers;   // entity * events of the table + event. The function plus 1, or 0
    const uint32_t *migrations; // the function of each migrate block, by first_migration
    const bool *used_modules;   // by the index in the table
    uint32_t slots;             // the most that a function needs
    uint32_t calls;
} Module;

// Reads and verifies a module against the host table. The bytes must outlive the module.
[[nodiscard]] bool module_read(Arena *arena, Text bytes, const HostTable *table, Module *out, Problem *why);

// The source line of an instruction, or 0.
[[nodiscard]] uint32_t module_line(const Module *module, uint32_t instruction);

#endif
