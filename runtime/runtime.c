// The host side of a module: limits, grants, instances, events and commands.
#include "values.h"

#include <stdlib.h>
#include <string.h>

enum { NO_NAME = 4001, NO_GRANT = 5004, BAD_USE = 4005 };

typedef struct {
    MoaQuery query;
    MoaCommand command;
    void *user;
} Binding;

typedef struct {
    const HostFunction *function;
    size_t first; // its first argument
} QueuedCommand;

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
};

static void give_error(MoaError *error, const Problem *why) {
    if (error != nullptr) {
        error->code = why->code;
        memcpy(error->text, why->text, sizeof error->text);
    }
}
static_assert(sizeof((MoaError){}.text) == sizeof((Problem){}.text));

static bool list_table(MoaRuntime *runtime) {
    const HostTable *table = &runtime->table;
    runtime->functions = (const HostFunction **)arena_take(&runtime->arena, (size_t)table->function_count + 1,
                                                           sizeof *runtime->functions);
    runtime->events =
        (const HostEvent **)arena_take(&runtime->arena, (size_t)table->event_count + 1, sizeof *runtime->events);
    runtime->bindings = arena_take(&runtime->arena, (size_t)table->function_count + 1, sizeof *runtime->bindings);
    uint32_t most = 0;
    for (uint32_t i = 0; i < table->module_count; i++) {
        const HostModule *module = &table->modules[i];
        for (uint32_t j = 0; j < module->function_count; j++) {
            runtime->functions[module->functions[j].id] = &module->functions[j];
            most = module->functions[j].param_count > most ? module->functions[j].param_count : most;
        }
        for (uint32_t j = 0; j < module->event_count; j++) {
            runtime->events[module->events[j].id] = &module->events[j];
        }
    }
    runtime->args = arena_take(&runtime->arena, (size_t)most + 1, sizeof *runtime->args);
    return true;
}

MoaRuntime *moa_runtime_new(const MoaHost *host, const char *table, size_t size, MoaError *error) {
    Problem why = {};
    const MoaLimits *limits = &host->limits;
    if (host->alive == nullptr || host->report == nullptr) {
        (void)problem_set(&why, BAD_USE, "the host has no function for alive or report");
    } else if (limits->memory_pages == 0 || limits->state_bytes == 0 || limits->stack_bytes == 0 ||
               limits->commands_per_event == 0 || limits->fuel_per_event == 0 || limits->steps_per_event == 0 ||
               limits->fuel_per_event > INT64_MAX) {
        (void)problem_set(&why, BAD_USE, "a limit of the host is missing or too large");
    } else {
        MoaRuntime *runtime = calloc(1, sizeof *runtime);
        if (runtime == nullptr) {
            (void)problem_set(&why, BAD_USE, "there is no memory for a runtime");
        } else {
            runtime->host = *host;
            const Text json = text_copy(&runtime->arena, (Text){table, size});
            if (table_read(&runtime->arena, json, &runtime->table, &why) && list_table(runtime)) {
                return runtime;
            }
            moa_runtime_free(runtime);
        }
    }
    give_error(error, &why);
    return nullptr;
}

static void free_instance(MoaInstance *instance) {
    free(instance->state);
    free(instance);
}

static void free_module(MoaModule *module) {
    free(module->machine.memory);
    free(module->whole);
    free(module->machine.slots);
    free(module->machine.frames);
    arena_free(&module->arena);
    free(module);
}

void moa_runtime_free(MoaRuntime *runtime) {
    if (runtime == nullptr) {
        return;
    }
    for (size_t i = 0; i < runtime->instance_count; i++) {
        free_instance(runtime->instances[i]);
    }
    while (runtime->modules != nullptr) {
        MoaModule *module = runtime->modules;
        runtime->modules = module->next;
        free_module(module);
    }
    free((void *)runtime->instances);
    buffer_free(&runtime->scratch);
    buffer_free(&runtime->commands);
    buffer_free(&runtime->values);
    buffer_free(&runtime->bytes);
    arena_free(&runtime->arena);
    free(runtime);
}

void moa_runtime_set_tick(MoaRuntime *runtime, uint64_t tick) {
    runtime->tick = tick;
}

static Binding *find_binding(MoaRuntime *runtime, const char *module, const char *name, bool is_command,
                             MoaError *error) {
    const HostModule *host = table_module(&runtime->table, text_of(module));
    const HostFunction *function = host == nullptr ? nullptr : module_function(host, text_of(name));
    if (function == nullptr || function->is_command != is_command) {
        Problem why = {};
        (void)problem_set(&why, NO_NAME, "the host table has no %s %s in %s", is_command ? "command" : "query", name,
                          module);
        give_error(error, &why);
        return nullptr;
    }
    return &runtime->bindings[function->id];
}

bool moa_bind_query(MoaRuntime *runtime, const char *module, const char *name, MoaQuery query, void *user,
                    MoaError *error) {
    Binding *binding = find_binding(runtime, module, name, false, error);
    if (binding != nullptr) {
        binding->query = query;
        binding->user = user;
    }
    return binding != nullptr;
}

bool moa_bind_command(MoaRuntime *runtime, const char *module, const char *name, MoaCommand command, void *user,
                      MoaError *error) {
    Binding *binding = find_binding(runtime, module, name, true, error);
    if (binding != nullptr) {
        binding->command = command;
        binding->user = user;
    }
    return binding != nullptr;
}

int moa_event(const MoaRuntime *runtime, const char *module, const char *name) {
    const HostModule *host = table_module(&runtime->table, text_of(module));
    const HostEvent *event = host == nullptr ? nullptr : module_event(host, text_of(name));
    return event == nullptr ? -1 : (int)event->id;
}

// True when the value is or holds a handle of an entity that is gone.
static bool holds_dead(const MoaRuntime *runtime, const Type *type, const MoaValue *value) {
    if (type->kind == TYPE_ENTITY) {
        return !runtime->host.alive(runtime->host.user, value->as.entity);
    }
    for (uint32_t i = 0; type->kind == TYPE_STRUCT && i < type->count; i++) {
        const MoaValue part =
            value_from_bytes(type->fields[i].type, (const uint8_t *)value->bytes + type->fields[i].offset);
        if (holds_dead(runtime, type->fields[i].type, &part)) {
            return true;
        }
    }
    return false;
}

// Reads the arguments of a call from its slots. Bytes still point into the memory of the module.
static const uint64_t *read_args(MoaRuntime *runtime, const Machine *machine, const HostFunction *function,
                                 const uint64_t *slots, size_t *copied) {
    for (uint32_t i = 0; i < function->param_count; i++) {
        const Type *type = function->params[i].type;
        MoaValue *value = &runtime->args[i];
        if (type->kind == TYPE_STR || type->kind == TYPE_STRUCT) {
            const uint32_t size = type->kind == TYPE_STR ? (uint32_t)slots[1] : type->size;
            const uint8_t *bytes = machine_bytes(machine, (uint32_t)slots[0], size);
            slots += type->kind == TYPE_STR ? 2 : 1;
            if (bytes == nullptr) {
                return nullptr;
            }
            *value = (MoaValue){.kind = (MoaKind)type->kind, .bytes = bytes, .size = size};
            *copied += size;
        } else {
            *value = value_from_slot(type, *slots++);
        }
        if (!function->accepts_dead && holds_dead(runtime, type, value)) {
            return nullptr;
        }
    }
    return slots;
}

// Copies the bytes of an argument to a place where a struct has its one form.
static void copy_bytes(const Type *type, const MoaValue *value, uint8_t *to) {
    if (value->size > 0) {
        memcpy(to, value->bytes, value->size);
    }
    if (type->kind == TYPE_STRUCT) {
        settle_type(type, to);
    }
}

// The space of a piece of bytes. Each starts at 8 bytes, so a host can read a struct in place.
static size_t spaced(size_t size) {
    return (size + 7) / 8 * 8;
}

static FaultCode run_query(MoaRuntime *runtime, Machine *machine, const HostFunction *function, uint64_t *slots) {
    size_t copied = 0;
    const uint64_t *rest = read_args(runtime, machine, function, slots, &copied);
    const Type *type = function->result;
    const bool compound = type_is_compound(type);
    const size_t padding = (size_t)8 * function->param_count;
    runtime->scratch.size = 0;
    if (rest == nullptr || !buffer_reserve(&runtime->scratch, spaced(type->size) + copied + padding)) {
        return FAULT_HOST;
    }
    uint8_t *result_bytes = runtime->scratch.at;
    memset(result_bytes, 0, type->size);
    uint8_t *to = result_bytes + spaced(type->size);
    for (uint32_t i = 0; i < function->param_count; i++) {
        MoaValue *value = &runtime->args[i];
        if (value->kind == MOA_STR || value->kind == MOA_STRUCT) {
            copy_bytes(function->params[i].type, value, to);
            value->bytes = to;
            to += spaced(value->size);
        }
    }
    MoaValue result = {.kind = (MoaKind)type->kind, .size = compound ? type->size : 0};
    const Binding *binding = &runtime->bindings[function->id];
    if (!binding->query(binding->user, runtime->args, function->param_count, &result,
                        compound ? result_bytes : nullptr) ||
        result.kind != (MoaKind)type->kind) {
        return FAULT_HOST;
    }
    if (!compound) {
        slots[0] = value_to_slot(type, &result);
        return FAULT_NONE;
    }
    uint8_t *place = machine_bytes(machine, (uint32_t)*rest, type->size);
    if (place == nullptr) {
        return FAULT_HOST;
    }
    settle_type(type, result_bytes);
    memcpy(place, result_bytes, type->size);
    machine_mark_written(machine, (uint32_t)*rest, type->size);
    return FAULT_NONE;
}

static FaultCode queue_command(MoaRuntime *runtime, const Machine *machine, const HostFunction *function,
                               const uint64_t *slots) {
    if (runtime->command_count == runtime->host.limits.commands_per_event) {
        return FAULT_COMMANDS;
    }
    size_t copied = 0;
    const size_t padding = (size_t)8 * function->param_count;
    if (read_args(runtime, machine, function, slots, &copied) == nullptr ||
        !buffer_reserve(&runtime->commands, sizeof(QueuedCommand)) ||
        !buffer_reserve(&runtime->values, function->param_count * sizeof(MoaValue)) ||
        !buffer_reserve(&runtime->bytes, copied + padding)) {
        return FAULT_HOST;
    }
    const QueuedCommand command = {.function = function, .first = runtime->values.size / sizeof(MoaValue)};
    memcpy(runtime->commands.at + runtime->commands.size, &command, sizeof command);
    runtime->commands.size += sizeof command;
    for (uint32_t i = 0; i < function->param_count; i++) {
        MoaValue value = runtime->args[i];
        if (value.kind == MOA_STR || value.kind == MOA_STRUCT) {
            copy_bytes(function->params[i].type, &value, runtime->bytes.at + runtime->bytes.size);
            value.bytes = nullptr;
            value.as.natural = runtime->bytes.size;
            runtime->bytes.size += spaced(value.size);
        }
        memcpy(runtime->values.at + runtime->values.size, &value, sizeof value);
        runtime->values.size += sizeof value;
    }
    runtime->command_count++;
    return FAULT_NONE;
}

static FaultCode call_host(Machine *machine, uint32_t import, uint64_t *slots) {
    const MoaModule *module = machine->owner;
    const HostFunction *function = module->code.imports[import];
    return function->is_command ? queue_command(module->runtime, machine, function, slots)
                                : run_query(module->runtime, machine, function, slots);
}

static void send_commands(MoaRuntime *runtime) {
    // The heap gives both buffers the alignment of every type.
    const QueuedCommand *commands = (const void *)runtime->commands.at;
    MoaValue *values = (void *)runtime->values.at;
    for (uint32_t i = 0; i < runtime->command_count; i++) {
        const HostFunction *function = commands[i].function;
        MoaValue *args = function->param_count == 0 ? runtime->args : values + commands[i].first;
        for (uint32_t j = 0; j < function->param_count; j++) {
            if (args[j].kind == MOA_STR || args[j].kind == MOA_STRUCT) {
                args[j].bytes = runtime->bytes.at + args[j].as.natural;
                args[j].as.natural = 0;
            }
        }
        const Binding *binding = &runtime->bindings[function->id];
        binding->command(binding->user, args, function->param_count);
    }
}

static bool check_grants(const MoaRuntime *runtime, const Module *code, const char *const *grants, size_t count,
                         Problem *why) {
    for (uint32_t i = 0; i < runtime->table.module_count; i++) {
        const Text name = runtime->table.modules[i].versioned;
        bool granted = !code->used_modules[i];
        for (size_t j = 0; !granted && j < count; j++) {
            granted = text_is(name, grants[j]);
        }
        if (!granted) {
            return problem_set(why, NO_GRANT, "the host does not grant %.*s", (int)name.size, name.at);
        }
    }
    for (uint32_t i = 0; i < code->import_count; i++) {
        const Binding *binding = &runtime->bindings[code->imports[i]->id];
        if (binding->query == nullptr && binding->command == nullptr) {
            return problem_set(why, NO_NAME, "the host has no code for %.*s of %.*s", (int)code->imports[i]->name.size,
                               code->imports[i]->name.at, (int)code->imports[i]->module->versioned.size,
                               code->imports[i]->module->versioned.at);
        }
    }
    return true;
}

static bool check_limits(const MoaLimits *limits, const Module *code, Problem *why) {
    if (code->pages > limits->memory_pages) {
        return problem_set(why, NO_GRANT, "the module needs %u pages and the host allows %u", code->pages,
                           limits->memory_pages);
    }
    if (code->layout.stack_bytes > limits->stack_bytes) {
        return problem_set(why, NO_GRANT, "the module needs %u stack bytes and the host allows %u",
                           code->layout.stack_bytes, limits->stack_bytes);
    }
    for (uint32_t i = 0; i < code->layout.entity_count; i++) {
        const LayoutEntity *entity = &code->layout.entities[i];
        if (entity->size > limits->state_bytes) {
            return problem_set(why, NO_GRANT, "%.*s needs %u state bytes and the host allows %u",
                               (int)entity->name.size, entity->name.at, entity->size, limits->state_bytes);
        }
    }
    return true;
}

static bool take_memory(MoaModule *module, Problem *why) {
    Machine *machine = &module->machine;
    const Module *code = &module->code;
    machine->module = code;
    machine->memory_size = (size_t)code->pages * WASM_PAGE_BYTES;
    machine->memory = calloc(machine->memory_size, 1);
    module->whole = calloc(machine->memory_size, 1);
    machine->slots = calloc((size_t)code->slots + 1, sizeof *machine->slots);
    machine->frames = calloc((size_t)code->calls + 1, sizeof *machine->frames);
    machine->dirty_low = SIZE_MAX;
    machine->call = call_host;
    machine->owner = module;
    if (machine->memory == nullptr || module->whole == nullptr || machine->slots == nullptr ||
        machine->frames == nullptr) {
        return problem_set(why, NO_GRANT, "there is no memory for the module");
    }
    for (uint32_t i = 0; i < code->data_count; i++) {
        if (code->data[i].size > 0) {
            memcpy(module->whole + code->data[i].at, code->data[i].bytes, code->data[i].size);
        }
    }
    memcpy(machine->memory, module->whole, machine->memory_size);
    return true;
}

MoaModule *moa_module_load(MoaRuntime *runtime, const void *wasm, size_t size, const char *const *grants,
                           size_t grant_count, MoaError *error) {
    Problem why = {};
    MoaModule *module = calloc(1, sizeof *module);
    if (module == nullptr) {
        (void)problem_set(&why, NO_GRANT, "there is no memory for the module");
        give_error(error, &why);
        return nullptr;
    }
    module->runtime = runtime;
    const Text bytes = text_copy(&module->arena, (Text){wasm, size});
    if (!module_read(&module->arena, bytes, &runtime->table, &module->code, &why) ||
        !check_grants(runtime, &module->code, grants, grant_count, &why) ||
        !check_limits(&runtime->host.limits, &module->code, &why) || !take_memory(module, &why)) {
        give_error(error, &why);
        free_module(module);
        return nullptr;
    }
    module->next = runtime->modules;
    runtime->modules = module;
    return module;
}

// Frees every instance that is marked as removed.
static void sweep(MoaRuntime *runtime) {
    size_t kept = 0;
    for (size_t i = 0; i < runtime->instance_count; i++) {
        if (runtime->instances[i]->removed) {
            free_instance(runtime->instances[i]);
        } else {
            runtime->instances[kept++] = runtime->instances[i];
        }
    }
    runtime->instance_count = kept;
    runtime->sweeps = false;
}

bool moa_module_free(MoaModule *module) {
    MoaRuntime *runtime = module->runtime;
    if (runtime->busy) {
        return false;
    }
    for (size_t i = 0; i < runtime->instance_count; i++) {
        runtime->instances[i]->removed = runtime->instances[i]->module == module;
    }
    sweep(runtime);
    MoaModule **link = &runtime->modules;
    while (*link != module) {
        link = &(*link)->next;
    }
    *link = module->next;
    free_module(module);
    return true;
}

static MoaInstance *new_instance(MoaModule *module, uint32_t kind, MoaEntity entity) {
    const LayoutEntity *layout = &module->code.layout.entities[kind];
    MoaInstance *instance = calloc(1, sizeof *instance);
    uint8_t *state = calloc((size_t)layout->size + 1, 1);
    if (instance == nullptr || state == nullptr) {
        free(instance);
        free(state);
        return nullptr;
    }
    *instance = (MoaInstance){.module = module, .entity = entity, .kind = kind, .state = state};
    if (layout->size > 0) {
        memcpy(state, layout->initial, layout->size);
        settle_fields(layout->fields, layout->field_count, layout->size, state);
    }
    return instance;
}

static bool reserve_instance(MoaRuntime *runtime) {
    if (runtime->instance_count < runtime->instance_room) {
        return true;
    }
    const size_t room = 2 * runtime->instance_room + 16;
    MoaInstance **grown = (MoaInstance **)realloc((void *)runtime->instances, room * sizeof *grown);
    if (grown == nullptr) {
        return false;
    }
    runtime->instances = grown;
    runtime->instance_room = room;
    return true;
}

MoaInstance *moa_attach(MoaModule *module, const char *behavior, MoaEntity entity, MoaError *error) {
    Problem why = {};
    MoaRuntime *runtime = module->runtime;
    const Layout *layout = &module->code.layout;
    uint32_t kind = 0;
    while (kind < layout->entity_count && !text_is(layout->entities[kind].name, behavior)) {
        kind++;
    }
    MoaInstance *instance = nullptr;
    if (kind == layout->entity_count) {
        (void)problem_set(&why, NO_NAME, "the module has no entity %s", behavior);
    } else if (entity == 0) {
        (void)problem_set(&why, BAD_USE, "0 is no entity");
    } else {
        instance = reserve_instance(runtime) ? new_instance(module, kind, entity) : nullptr;
        (void)problem_set(&why, BAD_USE, "there is no memory for an instance");
    }
    if (instance == nullptr) {
        give_error(error, &why);
        return nullptr;
    }
    size_t at = runtime->instance_count++;
    for (; at > 0 && runtime->instances[at - 1]->entity > entity; at--) {
        runtime->instances[at] = runtime->instances[at - 1];
    }
    runtime->instances[at] = instance;
    return instance;
}

void moa_detach(MoaInstance *instance) {
    MoaRuntime *runtime = instance->module->runtime;
    instance->removed = true;
    if (runtime->busy) {
        runtime->sweeps = true;
    } else {
        sweep(runtime);
    }
}

static bool args_fit(const MoaRuntime *runtime, int event, const MoaValue *args, size_t count) {
    if (event < 0 || (uint32_t)event >= runtime->table.event_count || count != runtime->events[event]->param_count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (args[i].kind != (MoaKind)runtime->events[event]->params[i].type->kind) {
            return false;
        }
    }
    return true;
}

static void restore_memory(MoaModule *module) {
    Machine *machine = &module->machine;
    if (machine->dirty_high > machine->dirty_low) {
        memcpy(machine->memory + machine->dirty_low, module->whole + machine->dirty_low,
               machine->dirty_high - machine->dirty_low);
    }
    machine->dirty_low = SIZE_MAX;
    machine->dirty_high = 0;
}

static void report_fault(const MoaInstance *instance, int event, FaultCode code) {
    const MoaRuntime *runtime = instance->module->runtime;
    const Text behavior = instance->module->code.layout.entities[instance->kind].name;
    const Text name = runtime->events[event]->name;
    const MoaFault fault = {
        .code = (int)code,
        .instance = (MoaInstance *)instance,
        .entity = instance->entity,
        .behavior = behavior.at,
        .behavior_size = behavior.size,
        .event = name.at,
        .event_size = name.size,
        .tick = runtime->tick,
        .line = instance->module->machine.line,
    };
    runtime->host.report(runtime->host.user, &fault);
}

// Runs one handler whose arguments fit. The runtime is busy meanwhile.
static MoaOutcome run_handler(MoaInstance *instance, int event, const MoaValue *args, size_t count) {
    MoaModule *module = instance->module;
    MoaRuntime *runtime = module->runtime;
    Machine *machine = &module->machine;
    const Layout *layout = &module->code.layout;
    const LayoutEntity *entity = &layout->entities[instance->kind];
    const uint32_t handler =
        module->code.handlers[(size_t)instance->kind * runtime->table.event_count + (uint32_t)event];
    if (instance->stopped || handler == 0) {
        return (MoaOutcome){.status = instance->stopped ? MOA_STOPPED : MOA_UNHANDLED};
    }
    uint8_t *record = machine->memory + layout->record_at;
    memcpy(record, instance->state, entity->size);
    machine_mark_written(machine, layout->record_at, entity->size);
    machine->slots[0] = instance->entity;
    for (size_t i = 0; i < count; i++) {
        machine->slots[i + 1] = value_to_slot(runtime->events[event]->params[i].type, &args[i]);
    }
    const uint64_t fuel = runtime->host.limits.fuel_per_event;
    const uint64_t steps = runtime->host.limits.steps_per_event;
    machine->fuel = (int64_t)fuel;
    machine->steps = steps;
    runtime->command_count = 0;
    runtime->commands.size = 0;
    runtime->values.size = 0;
    runtime->bytes.size = 0;
    const FaultCode fault = machine_run(machine, handler - 1);
    // A module of another compiler could write any number to moa.fuel.
    const uint64_t left = machine->fuel < 0 ? 0 : (uint64_t)machine->fuel;
    MoaOutcome outcome = {
        .status = fault == FAULT_NONE ? MOA_DONE : MOA_FAULTED,
        .fault = (int)fault,
        .fuel = left < fuel ? fuel - left : 0,
        .steps = steps - machine->steps,
    };
    if (fault == FAULT_NONE) {
        memcpy(instance->state, record, entity->size);
        settle_fields(entity->fields, entity->field_count, entity->size, instance->state);
        outcome.commands = runtime->command_count;
        restore_memory(module);
        send_commands(runtime);
    } else {
        instance->stopped = true;
        restore_memory(module);
        report_fault(instance, event, fault);
    }
    return outcome;
}

static void finish(MoaRuntime *runtime) {
    runtime->busy = false;
    if (runtime->sweeps) {
        sweep(runtime);
    }
}

MoaOutcome moa_send(MoaInstance *instance, int event, const MoaValue *args, size_t count) {
    MoaRuntime *runtime = instance->module->runtime;
    if (runtime->busy) {
        return (MoaOutcome){.status = MOA_BUSY};
    }
    if (!args_fit(runtime, event, args, count)) {
        return (MoaOutcome){.status = MOA_BAD_ARGUMENTS};
    }
    runtime->busy = true;
    const MoaOutcome outcome = run_handler(instance, event, args, count);
    finish(runtime);
    return outcome;
}

int moa_send_all(MoaRuntime *runtime, int event, const MoaValue *args, size_t count) {
    if (runtime->busy || !args_fit(runtime, event, args, count)) {
        return -1;
    }
    // A command may attach, so the walk goes over the instances there are now.
    const size_t total = runtime->instance_count;
    MoaInstance **now = (MoaInstance **)calloc(total + 1, sizeof *now);
    if (now == nullptr) {
        return -1;
    }
    if (total > 0) {
        memcpy((void *)now, (const void *)runtime->instances, total * sizeof *now);
    }
    int faults = 0;
    runtime->busy = true;
    for (size_t i = 0; i < total; i++) {
        if (!now[i]->removed) {
            faults += run_handler(now[i], event, args, count).status == MOA_FAULTED;
        }
    }
    finish(runtime);
    free((void *)now);
    return faults;
}

MoaEntity moa_instance_entity(const MoaInstance *instance) {
    return instance->entity;
}

bool moa_instance_stopped(const MoaInstance *instance) {
    return instance->stopped;
}

const void *moa_state(const MoaInstance *instance, size_t *size) {
    *size = instance->module->code.layout.entities[instance->kind].size;
    return instance->state;
}

bool moa_state_restore(MoaInstance *instance, const void *bytes, size_t size, bool stopped) {
    const LayoutEntity *entity = &instance->module->code.layout.entities[instance->kind];
    if (instance->module->runtime->busy || size != entity->size) {
        return false;
    }
    if (size > 0) {
        memcpy(instance->state, bytes, size);
        settle_fields(entity->fields, entity->field_count, entity->size, instance->state);
    }
    instance->stopped = stopped;
    return true;
}

bool moa_state_field(const MoaInstance *instance, const char *name, MoaValue *out) {
    const LayoutEntity *entity = &instance->module->code.layout.entities[instance->kind];
    for (uint32_t i = 0; i < entity->field_count; i++) {
        if (text_is(entity->fields[i].name, name)) {
            *out = value_from_bytes(entity->fields[i].type, instance->state + entity->fields[i].offset);
            return true;
        }
    }
    return false;
}
