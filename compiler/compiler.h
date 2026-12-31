// Turns the source of one .moa file into one WebAssembly module.
#ifndef MOA_COMPILER_COMPILER_H
#define MOA_COMPILER_COMPILER_H

#include "table.h"

// A place counts lines and columns from 1. A column counts characters.
typedef struct {
    int code; // a code of docs/specification/MoaConformance.md
    uint32_t line;
    uint32_t column;
    uint32_t end_line;
    uint32_t end_column;
    Text text;
} Diagnostic;

typedef struct {
    Diagnostic *items;
    size_t count;
    size_t room;
} Diagnostics;

// What moa.json asks for, held against the host table.
typedef struct {
    Text name;
    Text version;
    const HostTable *table;
    const HostModule *const *requests;
    size_t request_count;
} Package;

[[nodiscard]] bool package_read(Arena *arena, Text manifest, const HostTable *table, Package *out, Problem *why);

// Gives the module, or false with one diagnostic or more. The first error of the tokens or the
// syntax ends the work. Errors of meaning come all at once.
[[nodiscard]] bool moa_compile(Arena *arena, Text source, const Package *package, Diagnostics *out, Text *wasm);

// The same without a module.
[[nodiscard]] bool moa_check(Arena *arena, Text source, const Package *package, Diagnostics *out);

#endif
