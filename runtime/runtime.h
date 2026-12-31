// What the files of the runtime share. A host includes include/moa.h alone.
#ifndef MOA_RUNTIME_RUNTIME_H
#define MOA_RUNTIME_RUNTIME_H

#include "values.h"

typedef struct {
    MoaQuery query;
    MoaCommand command;
    void *user;
} Binding;

struct MoaInstance {
    MoaModule *module;
    MoaEntity entity;
    uint32_t kind; // the index of the entity declaration
    bool stopped;
    bool removed;
    uint8_t *state;
};

struct MoaModule {
    MoaRuntime *runtime;
    MoaModule *next;
    Arena arena;
    Module code;
    Machine machine;
    uint8_t *whole; // the memory as it is before a handler
};

struct MoaRuntime {
    MoaHost host;
    Arena arena;
    HostTable table;
    const HostFunction **functions; // by id
    const HostEvent **events;       // by id
    Binding *bindings;              // by the id of a function
    MoaModule *modules;
    MoaInstance **instances; // by entity, then in the order they were attached
    size_t instance_count;
    size_t instance_room;
    MoaValue *args; // of the host function that is called
    uint64_t tick;
    bool busy;
    bool sweeps; // an instance was detached while a handler ran
    Buffer scratch;
    // The commands of the running handler. Bytes are offsets until the handler ends.
    Buffer commands;
    Buffer values;
    Buffer bytes;
    uint32_t command_count;
    Arena report; // the dropped fields of the last reload
};

// Reads, checks and prepares a module that is in no list yet. Null with a reason when it is refused.
[[nodiscard]] MoaModule *module_open(MoaRuntime *runtime, const void *wasm, size_t size, const char *const *grants,
                                     size_t grant_count, Problem *why);

// Frees a module that no list and no instance names.
void module_close(MoaModule *module);

// Points the machine at the module that holds it.
void module_link(MoaModule *module);

// Undoes what a call wrote to the memory.
void module_restore(MoaModule *module);

// The state of a new entity, or null when there is no memory.
[[nodiscard]] uint8_t *state_new(const LayoutEntity *layout);

#endif
