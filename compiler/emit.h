// Code of a module before its addresses and function numbers are known.
#ifndef MOA_COMPILER_EMIT_H
#define MOA_COMPILER_EMIT_H

#include "check.h"
#include "module.h"

// Takes its value from the fuel, or stands for nothing when that is 0. It never stands in a file.
enum { OP_BURN = 0x300 };

// Where the state of an entity stands in the memory.
enum { RECORD_AT = 1024 };

// What is added to the value of an instruction once the module is laid out.
typedef enum {
    REF_NONE,
    REF_IMPORT,   // the number of an import
    REF_HELPER,   // the number of a helper
    REF_FUNCTION, // the number of a function of the source
    REF_FRAME,    // an offset in the frame of the function
    REF_DATA,     // an offset in the constants
} RefKind;

typedef struct {
    unsigned op;
    RefKind ref;
    uint32_t line; // 0 in a helper
    uint64_t value;
} Op;

typedef struct {
    WasmSignature type;
    WasmType *locals; // those after the parameters
    uint32_t local_count;
    uint32_t local_room;
    Op *ops;
    size_t count;
    size_t room;
    uint32_t frame_size;
    uint32_t frame_at; // from the start of the stack
    uint32_t height;   // of this frame and those of the deepest call
    bool placed;
    uint32_t number; // among the functions of the source
} Code;

typedef enum {
    HELPER_BURN,
    HELPER_INDEX32,
    HELPER_INDEX64,
    HELPER_DIVIDE, // by its instruction
    HELPER_NAN32,
    HELPER_NAN64,
    HELPER_EQUAL, // by its type
} HelperKind;

typedef struct {
    HelperKind kind;
    unsigned op;
    const Type *type;
    Code code;
} Helper;

typedef struct {
    uint32_t at;
    Text bytes;
} DataPiece;

typedef struct {
    Program *program;
    Arena *arena;
    const HostFunction **imports;
    uint32_t import_count;
    uint32_t import_room;
    Helper **helpers;
    uint32_t helper_count;
    uint32_t helper_room;
    Function **functions;
    uint32_t function_count;
    Bytes data;
    DataPiece *pieces;
    size_t piece_count;
    size_t piece_room;
} Output;

void add_op(Arena *arena, Code *code, unsigned op, RefKind ref, uint64_t value, uint32_t line);
[[nodiscard]] uint32_t add_local(Arena *arena, Code *code, WasmType type);

// Gives the number of a helper and builds it when it is new.
[[nodiscard]] uint32_t get_helper(Output *out, HelperKind kind, unsigned op, const Type *type);

// The instructions that read and write a scalar.
[[nodiscard]] unsigned load_op(const Type *type);
[[nodiscard]] unsigned store_op(const Type *type);
[[nodiscard]] unsigned equal_op(const Type *type);

// Builds the code of every function.
void emit_functions(Output *out);

// Lays out the memory and writes the module. False after a report when it needs too much.
[[nodiscard]] bool write_module(Output *out, Text *wasm);

#endif
