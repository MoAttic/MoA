// Checks function bodies and turns them into instructions with resolved jumps.
#ifndef MOA_CONTRACT_VERIFY_H
#define MOA_CONTRACT_VERIFY_H

#include "module.h"

typedef struct {
    Arena *arena;
    Module *module;
    Problem *why;
    const WasmSignature *types;
    uint32_t type_count;
    const WasmSignature *import_types;
    ModuleFunction *functions;
    Instruction *code;
    uint32_t *offsets;
    uint32_t code_count;
    uint32_t code_room;
} Verifier;

// The body stands at the given offset of the file.
[[nodiscard]] bool verify_function(Verifier *in, Reader body, uint32_t offset, uint32_t index);

// Refuses recursion and finds the deepest call.
[[nodiscard]] bool verify_calls(Verifier *in);

#endif
