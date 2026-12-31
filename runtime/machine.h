// Runs the instructions of a verified module.
#ifndef MOA_RUNTIME_MACHINE_H
#define MOA_RUNTIME_MACHINE_H

#include "module.h"

typedef struct Machine Machine;

typedef struct {
    uint32_t at; // the instruction to go on with
    uint32_t base;
} Frame;

struct Machine {
    const Module *module;
    uint8_t *memory;
    size_t memory_size;
    uint64_t *slots; // module->slots of them
    Frame *frames;   // module->calls of them
    int64_t fuel;
    int32_t fault; // the global moa.fault
    uint64_t steps;
    uint32_t line; // of a fault
    // Every byte that was written since the memory was whole lies between these.
    size_t dirty_low;
    size_t dirty_high;
    // Calls a host function. The arguments stand at slots, and the result goes there.
    FaultCode (*call)(Machine *machine, uint32_t import, uint64_t *slots);
    void *owner;
};

// Runs a function with its arguments in the first slots. Gives FAULT_NONE or the reason it stopped.
[[nodiscard]] FaultCode machine_run(Machine *machine, uint32_t function);

// The address of so many bytes of the memory, or null when they are not all inside.
[[nodiscard]] uint8_t *machine_bytes(const Machine *machine, uint64_t at, uint64_t size);

void machine_mark_written(Machine *machine, uint64_t at, uint64_t size);

#endif
