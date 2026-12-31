// Swaps a module between two ticks and carries the state of its instances over.
// docs/specification/MoaHotReload.md defines the rules.
#include "digest.h"
#include "runtime.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { BAD_USE = 4005, UNSET_FIELD = 5001, BLOCK_FAULT = 5002, NO_ENTITY = 5003, NO_MEMORY = 5004, FIXED_RUN = 5006 };

static_assert(sizeof((MoaReload){}.digest) == DIGEST_TEXT);

// The new state of one instance.
typedef struct {
    MoaInstance *instance;
    uint32_t kind;
    uint8_t *state;
} Moved;

// Everything a swap needs. Nothing that runs changes before the plan is complete.
typedef struct {
    Arena arena;
    MoaModule *running;
    MoaModule *next;
    Moved *moved;
    size_t count;
    size_t **dropped; // for each old entity, how many instances lost each field
    uint32_t line;    // of a fault
    Problem why;
} Plan;

// The state of one instance on its way.
typedef struct {
    const LayoutEntity *old;
    const LayoutEntity *now;
    const uint8_t *from;
    uint8_t *to;
    bool *left; // the old fields that nothing took
    bool *set;  // the new fields that have a value
} Move;

static uint64_t now_us(void) {
    struct timespec now = {};
#ifdef TIME_MONOTONIC
    if (timespec_get(&now, TIME_MONOTONIC) == TIME_MONOTONIC) {
        return (uint64_t)now.tv_sec * 1000000 + (uint64_t)now.tv_nsec / 1000;
    }
#endif
    (void)timespec_get(&now, TIME_UTC);
    return (uint64_t)now.tv_sec * 1000000 + (uint64_t)now.tv_nsec / 1000;
}

// The time since a start. A wall clock may go back, which counts as no time.
static uint64_t since(uint64_t start) {
    const uint64_t now = now_us();
    return now > start ? now - start : 0;
}

// The index of a field, or the count when there is none.
static uint32_t find_field(const LayoutEntity *entity, Text name) {
    uint32_t index = 0;
    while (index < entity->field_count && !text_equal(entity->fields[index].name, name)) {
        index++;
    }
    return index;
}

// The index of an entity, or the count when there is none.
static uint32_t find_entity(const Layout *layout, Text name) {
    uint32_t index = 0;
    while (index < layout->entity_count && !text_equal(layout->entities[index].name, name)) {
        index++;
    }
    return index;
}

// Writes the variant of the same name. False when it is gone.
static bool move_variant(const Type *from, const uint8_t *bytes, const Type *to, uint8_t *out) {
    const uint64_t value = value_from_bytes(from, bytes).as.natural;
    for (uint32_t i = 0; i < from->count; i++) {
        for (uint32_t j = 0; from->variants[i].value == value && j < to->count; j++) {
            if (text_equal(from->variants[i].name, to->variants[j].name)) {
                memcpy(out, &to->variants[j].value, to->size);
                return true;
            }
        }
    }
    return false;
}

// Copies a value between two types of one shape. False when a variant in it is gone.
static bool move_shape(const Type *from, const uint8_t *bytes, const Type *to, uint8_t *out) {
    if (!type_holds(from, TYPE_ENUM)) {
        memcpy(out, bytes, from->size);
        return true;
    }
    if (from->kind == TYPE_ENUM) {
        return move_variant(from, bytes, to, out);
    }
    const bool list = from->kind == TYPE_ARRAY;
    bool whole = true;
    for (uint32_t i = 0; whole && i < from->count; i++) {
        const size_t at = list ? (size_t)i * from->element->size : from->fields[i].offset;
        whole = move_shape(list ? from->element : from->fields[i].type, bytes + at,
                           list ? to->element : to->fields[i].type, out + at);
    }
    return whole;
}

// True when the second type is another one that holds every value of the first.
static bool type_widens(const Type *from, const Type *to) {
    if (type_is_integer(from) && type_is_integer(to)) {
        return to->size > from->size && (type_is_signed(to) || !type_is_signed(from));
    }
    if (type_is_integer(from)) {
        // An f32 holds each integer of 24 bits and an f64 each of 53.
        return (to->kind == TYPE_F32 && from->size <= 2) || (to->kind == TYPE_F64 && from->size <= 4);
    }
    return from->kind == TYPE_F32 && to->kind == TYPE_F64;
}

static void widen(const Type *from, const uint8_t *bytes, const Type *to, uint8_t *out) {
    const MoaValue value = value_from_bytes(from, bytes);
    MoaValue wide = {.kind = (MoaKind)to->kind};
    if (type_is_integer(to)) {
        // Both members hold the value extended to 64 bits.
        wide.as.natural = value.as.natural;
    } else {
        double number = 0;
        if (type_is_signed(from)) {
            number = (double)value.as.integer;
        } else if (type_is_integer(from)) {
            number = (double)value.as.natural;
        } else {
            number = (double)value.as.f32;
        }
        if (to->kind == TYPE_F32) {
            wide.as.f32 = (float)number;
        } else {
            wide.as.f64 = number;
        }
    }
    const uint64_t slot = value_to_slot(to, &wide);
    memcpy(out, &slot, to->size);
}

// The automatic rules for a field that both versions have. False when the old value is left over.
static bool move_value(const Type *from, const uint8_t *bytes, const Type *to, uint8_t *out) {
    if (from->kind == TYPE_ENUM && to->kind == TYPE_ENUM) {
        return move_variant(from, bytes, to, out);
    }
    if (type_same_shape(from, to)) {
        return move_shape(from, bytes, to, out);
    }
    if (type_widens(from, to)) {
        widen(from, bytes, to, out);
        return true;
    }
    return false;
}

static void move_fields(const Move *move) {
    for (uint32_t i = 0; i < move->old->field_count; i++) {
        move->left[i] = true;
    }
    for (uint32_t i = 0; i < move->now->field_count; i++) {
        const TypeField *field = &move->now->fields[i];
        const uint32_t index = find_field(move->old, field->name);
        move->set[i] = true;
        if (index == move->old->field_count) {
            continue;
        }
        const TypeField *source = &move->old->fields[index];
        if (move_value(source->type, move->from + source->offset, field->type, move->to + field->offset)) {
            move->left[index] = false;
        } else {
            // A part of the field may be written. A block that reads the field finds its initializer.
            memcpy(move->to + field->offset, move->now->initial + field->offset, field->type->size);
            move->set[i] = false;
        }
    }
    settle_fields(move->now->fields, move->now->field_count, move->now->size, move->to);
}

// Gives a left over value to a parameter. An enum also goes to its integer type.
static bool move_argument(const Type *from, const uint8_t *bytes, const Type *to, uint8_t *out) {
    if (from->kind == TYPE_ENUM && from->base == to) {
        memcpy(out, bytes, to->size);
        return true;
    }
    return type_same_shape(from, to) && move_shape(from, bytes, to, out);
}

// Fills the arguments of a block and takes their fields. False when a parameter has no field.
static bool take_arguments(const Move *move, const LayoutMigration *block, uint8_t *args) {
    for (uint32_t i = 0; i < block->count; i++) {
        const TypeField *param = &block->params[i];
        const uint32_t index = find_field(move->old, param->name);
        if (index == move->old->field_count || !move->left[index]) {
            return false;
        }
        const TypeField *source = &move->old->fields[index];
        if (!move_argument(source->type, move->from + source->offset, param->type, args + param->offset)) {
            return false;
        }
    }
    for (uint32_t i = 0; i < block->count; i++) {
        move->left[find_field(move->old, block->params[i].name)] = false;
    }
    return true;
}

// The compiler refuses such a call, so only a module of another compiler comes here.
static FaultCode refuse_host(Machine *machine, uint32_t import, uint64_t *slots) {
    (void)machine;
    (void)import;
    (void)slots;
    return FAULT_MODULE;
}

static bool run_block(Plan *plan, const Move *move, MoaEntity self, uint32_t number, const uint8_t *args) {
    MoaModule *next = plan->next;
    Machine *machine = &next->machine;
    const Layout *layout = &next->code.layout;
    const LayoutMigration *block = &move->now->migrations[number];
    // module_read made sure that the state and the arguments fit the memory.
    uint8_t *record = machine->memory + layout->record_at;
    const uint32_t args_at = layout->stack_at + layout->stack_bytes;
    memcpy(record, move->to, move->now->size);
    machine_mark_written(machine, layout->record_at, move->now->size);
    memcpy(machine->memory + args_at, args, block->size);
    machine_mark_written(machine, args_at, block->size);
    machine->slots[0] = self;
    for (uint32_t i = 0; i < block->count; i++) {
        const TypeField *param = &block->params[i];
        const MoaValue value = value_from_bytes(param->type, args + param->offset);
        machine->slots[i + 1] =
            type_is_compound(param->type) ? args_at + param->offset : value_to_slot(param->type, &value);
    }
    machine->fuel = (int64_t)next->runtime->host.limits.fuel_per_event;
    machine->steps = next->runtime->host.limits.steps_per_event;
    const FaultCode fault = machine_run(machine, next->code.migrations[move->now->first_migration + number]);
    if (fault != FAULT_NONE) {
        plan->line = machine->line;
        return problem_set(&plan->why, BLOCK_FAULT, "a migrate block of %.*s faulted with MOA%d for the entity %llu",
                           (int)move->now->name.size, move->now->name.at, (int)fault, (unsigned long long)self);
    }
    memcpy(move->to, record, move->now->size);
    settle_fields(move->now->fields, move->now->field_count, move->now->size, move->to);
    module_restore(next);
    return true;
}

static bool run_blocks(Plan *plan, Arena *arena, const Move *move, MoaEntity self) {
    for (uint32_t i = 0; i < move->now->migration_count; i++) {
        const LayoutMigration *block = &move->now->migrations[i];
        uint8_t *args = arena_take(arena, block->size, 1);
        if (!take_arguments(move, block, args)) {
            continue;
        }
        if (!run_block(plan, move, self, i, args)) {
            return false;
        }
        for (uint32_t j = 0; j < block->assigned_count; j++) {
            move->set[block->assigned[j]] = true;
        }
    }
    return true;
}

static bool plan_instance(Plan *plan, Arena *arena, const Moved *moved) {
    const MoaInstance *instance = moved->instance;
    const LayoutEntity *old = &plan->running->code.layout.entities[instance->kind];
    const LayoutEntity *now = &plan->next->code.layout.entities[moved->kind];
    const Move move = {
        .old = old,
        .now = now,
        .from = instance->state,
        .to = moved->state,
        .left = arena_take(arena, (size_t)old->field_count + 1, sizeof(bool)),
        .set = arena_take(arena, (size_t)now->field_count + 1, sizeof(bool)),
    };
    move_fields(&move);
    if (!run_blocks(plan, arena, &move, instance->entity)) {
        return false;
    }
    for (uint32_t i = 0; i < now->field_count; i++) {
        if (!move.set[i]) {
            const Text field = now->fields[i].name;
            return problem_set(&plan->why, UNSET_FIELD,
                               "the old value of %.*s.%.*s does not fit and no migrate block sets the field",
                               (int)now->name.size, now->name.at, (int)field.size, field.at);
        }
    }
    for (uint32_t i = 0; i < old->field_count; i++) {
        const bool gone = find_field(now, old->fields[i].name) == now->field_count;
        plan->dropped[instance->kind][i] += move.left[i] && gone;
    }
    return true;
}

// Finds the instances and their new entities, before a block runs.
static bool list_instances(Plan *plan) {
    const MoaRuntime *runtime = plan->running->runtime;
    const Layout *old = &plan->running->code.layout;
    const Layout *now = &plan->next->code.layout;
    plan->dropped = (size_t **)arena_take(&plan->arena, (size_t)old->entity_count + 1, sizeof *plan->dropped);
    for (uint32_t i = 0; i < old->entity_count; i++) {
        plan->dropped[i] = arena_take(&plan->arena, (size_t)old->entities[i].field_count + 1, sizeof(size_t));
    }
    plan->moved = arena_take(&plan->arena, runtime->instance_count + 1, sizeof *plan->moved);
    for (size_t i = 0; i < runtime->instance_count; i++) {
        MoaInstance *instance = runtime->instances[i];
        if (instance->module != plan->running) {
            continue;
        }
        const Text name = old->entities[instance->kind].name;
        const uint32_t kind = find_entity(now, name);
        if (kind == now->entity_count) {
            return problem_set(&plan->why, NO_ENTITY, "the entity %.*s is in use and the new file does not have it",
                               (int)name.size, name.at);
        }
        plan->moved[plan->count++] = (Moved){.instance = instance, .kind = kind};
    }
    return true;
}

static bool make_plan(Plan *plan) {
    if (!list_instances(plan)) {
        return false;
    }
    plan->next->machine.call = refuse_host;
    bool good = true;
    for (size_t i = 0; good && i < plan->count; i++) {
        Moved *moved = &plan->moved[i];
        moved->state = state_new(&plan->next->code.layout.entities[moved->kind]);
        if (moved->state == nullptr) {
            return problem_set(&plan->why, NO_MEMORY, "there is no memory for the new states");
        }
        Arena arena = {};
        good = plan_instance(plan, &arena, moved);
        arena_free(&arena);
    }
    return good;
}

// Lists the dropped fields. The names outlive the old module.
static void report_dropped(const Plan *plan, MoaReload *report) {
    const Layout *old = &plan->running->code.layout;
    Arena *arena = &plan->running->runtime->report;
    size_t total = 0;
    for (uint32_t i = 0; i < old->entity_count; i++) {
        for (uint32_t j = 0; j < old->entities[i].field_count; j++) {
            total += plan->dropped[i][j] > 0;
        }
    }
    MoaDropped *list = arena_take(arena, total + 1, sizeof *list);
    size_t next = 0;
    for (uint32_t i = 0; i < old->entity_count; i++) {
        for (uint32_t j = 0; j < old->entities[i].field_count; j++) {
            if (plan->dropped[i][j] > 0) {
                list[next++] = (MoaDropped){
                    .behavior = text_copy(arena, old->entities[i].name).at,
                    .field = text_copy(arena, old->entities[i].fields[j].name).at,
                    .count = plan->dropped[i][j],
                };
            }
        }
    }
    report->dropped = list;
    report->dropped_count = total;
}

// Nothing here can fail. The shell of the new module takes the old contents.
static void swap_module(Plan *plan) {
    for (size_t i = 0; i < plan->count; i++) {
        Moved *moved = &plan->moved[i];
        MoaInstance *instance = moved->instance;
        uint8_t *old = instance->state;
        instance->state = moved->state;
        instance->kind = moved->kind;
        instance->stopped = false;
        moved->state = old;
    }
    MoaModule *running = plan->running;
    const MoaModule old = *running;
    *running = *plan->next;
    running->next = old.next;
    *plan->next = old;
    module_link(running);
}

static bool try_reload(Plan *plan, const void *wasm, size_t size, const char *const *grants, size_t grant_count,
                       MoaReload *report) {
    uint64_t start = now_us();
    plan->next = module_open(plan->running->runtime, wasm, size, grants, grant_count, &plan->why);
    report->verify_us = since(start);
    if (plan->next == nullptr) {
        return false;
    }
    start = now_us();
    const bool planned = make_plan(plan);
    report->migrate_us = since(start);
    if (planned) {
        report_dropped(plan, report);
        start = now_us();
        swap_module(plan);
        report->swap_us = since(start);
    }
    return planned;
}

// Frees what is not in use: the old module and states after a swap, the new ones after a refusal.
static void close_plan(Plan *plan) {
    for (size_t i = 0; i < plan->count; i++) {
        free(plan->moved[i].state);
    }
    if (plan->next != nullptr) {
        module_close(plan->next);
    }
    arena_free(&plan->arena);
}

MoaReload moa_module_reload(MoaModule *module, const void *wasm, size_t size, const char *const *grants,
                            size_t grant_count, MoaSession session) {
    MoaRuntime *runtime = module->runtime;
    MoaReload report = {.result = MOA_REFUSED, .tick = runtime->tick};
    Plan plan = {.running = module};
    digest_text(wasm, size, report.digest);
    for (size_t i = 0; i < runtime->instance_count; i++) {
        report.entities += runtime->instances[i]->module == module;
    }
    if (runtime->busy) {
        (void)problem_set(&plan.why, BAD_USE, "a handler or a command runs, and a reload stands between two ticks");
    } else if (session != MOA_SESSION_LOCAL) {
        (void)problem_set(&plan.why, FIXED_RUN, "the host is in a networked match or plays a replay");
    } else {
        arena_free(&runtime->report);
        if (try_reload(&plan, wasm, size, grants, grant_count, &report)) {
            report.result = MOA_SWAPPED;
        }
        report.line = plan.line;
        close_plan(&plan);
    }
    report.error.code = plan.why.code;
    memcpy(report.error.text, plan.why.text, sizeof report.error.text);
    return report;
}
