// The capability table of a host, read from moa.capabilities.json.
// docs/specification/MoaSandbox.md defines the file.
#ifndef MOA_CONTRACT_TABLE_H
#define MOA_CONTRACT_TABLE_H

#include "types.h"

typedef struct HostModule HostModule;

typedef struct {
    const HostModule *module;
    Text name;
    bool is_command;
    bool accepts_dead;
    uint32_t cost;
    uint32_t id; // counts through the whole table
    const TypeField *params;
    uint32_t param_count;
    const Type *result; // TYPE_NONE for a command
} HostFunction;

typedef struct {
    const HostModule *module;
    Text name;
    uint32_t id; // counts through the whole table
    const TypeField *params;
    uint32_t param_count;
} HostEvent;

struct HostModule {
    Text name;      // engine::sound
    Text versioned; // engine::sound@1
    const Type *structs;
    uint32_t struct_count;
    const HostFunction *functions;
    uint32_t function_count;
    const HostEvent *events;
    uint32_t event_count;
};

typedef struct {
    const HostModule *modules;
    uint32_t module_count;
    uint32_t function_count;
    uint32_t event_count;
} HostTable;

[[nodiscard]] bool table_read(Arena *arena, Text json, HostTable *out, Problem *why);

// Each gives null when there is none. The module name has its version.
[[nodiscard]] const HostModule *table_module(const HostTable *table, Text versioned);
[[nodiscard]] const HostFunction *module_function(const HostModule *module, Text name);
[[nodiscard]] const HostEvent *module_event(const HostModule *module, Text name);
[[nodiscard]] const Type *module_struct(const HostModule *module, Text name);

#endif
