// Declarations: names, types, constants, state, signatures and the graph of calls.
#include "check.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

enum {
    WRONG_TYPE = 3001,
    OUT_OF_RANGE = 3002,
    RECURSION = 3004,
    UNKNOWN_NAME = 3007,
    HIDDEN_NAME = 3008,
    BAD_STATE = 3010,
    NOT_CONSTANT = 3012,
    HOST_IN_MIGRATE = 3013,
    NO_TYPE = 3014,
    NO_HOST_NAME = 4001,
    NOT_REQUESTED = 4002,
    WRONG_HANDLER = 4004,
    SHARED_EVENT = 4006,
};

void complain(const Checker *in, int code, Range range, const char *format, ...) {
    va_list values;
    va_start(values, format);
    char text[400];
    (void)vsnprintf(text, sizeof text, format, values);
    va_end(values);
    (void)report(&in->program->report, code, range, "%s", text);
}

const Symbol *find_symbol(const Checker *in, Text name) {
    for (size_t i = 0; i < in->symbol_count; i++) {
        if (text_equal(in->symbols[i].name, name)) {
            return &in->symbols[i];
        }
    }
    return nullptr;
}

Builtin find_builtin(Text name) {
    static const char *const NAMES[] = {
        [BUILTIN_SQRT] = "sqrt", [BUILTIN_ABS] = "abs",     [BUILTIN_FLOOR] = "floor",
        [BUILTIN_CEIL] = "ceil", [BUILTIN_TRUNC] = "trunc", [BUILTIN_ROUND_EVEN] = "round_even",
        [BUILTIN_MIN] = "min",   [BUILTIN_MAX] = "max",     [BUILTIN_LEN] = "len",
    };
    for (int i = BUILTIN_SQRT; i <= (int)BUILTIN_LEN; i++) {
        if (text_is(name, NAMES[i])) {
            return (Builtin)i;
        }
    }
    return BUILTIN_NONE;
}

bool check_new_name(const Checker *in, Text name, Range range) {
    bool taken = find_builtin(name) != BUILTIN_NONE || type_named(name) != nullptr || find_symbol(in, name) != nullptr;
    for (size_t i = 0; !taken && i < in->local_count; i++) {
        taken = text_equal(in->locals[i]->name, name);
    }
    if (taken) {
        complain(in, HIDDEN_NAME, range, "the name %.*s is taken", (int)name.size, name.at);
    }
    return !taken;
}

void add_type(Program *program, const Type *type) {
    if (type->kind != TYPE_ENUM && type->kind != TYPE_STRUCT) {
        return;
    }
    for (uint32_t i = 0; i < program->type_count; i++) {
        if (program->types[i] == type) {
            return;
        }
    }
    if (program->type_count == program->type_room) {
        const uint32_t room = 2 * program->type_room + 16;
        const Type **grown = (const Type **)arena_take(program->arena, room, sizeof *grown);
        if (program->type_count > 0) {
            memcpy((void *)grown, (const void *)program->types, program->type_count * sizeof *grown);
        }
        program->types = grown;
        program->type_room = room;
    }
    program->types[program->type_count++] = type;
}

const Type *array_type(Checker *in, const Type *element, uint32_t count, Range range) {
    for (size_t i = 0; i < in->array_count; i++) {
        if (in->arrays[i]->element == element && in->arrays[i]->count == count) {
            return in->arrays[i];
        }
    }
    if (element->kind == TYPE_NONE || type_holds(element, TYPE_STR)) {
        complain(in, WRONG_TYPE, range, "an array cannot hold this type");
        return nullptr;
    }
    const Type *type = type_array(in->arena, element, count);
    if (type == nullptr) {
        complain(in, NO_TYPE, range, "an array has 1 element or more and at most 16 MiB");
        return nullptr;
    }
    if (in->array_count == in->array_room) {
        const size_t room = 2 * in->array_room + 16;
        const Type **grown = (const Type **)arena_take(in->arena, room, sizeof *grown);
        if (in->array_count > 0) {
            memcpy((void *)grown, (const void *)in->arrays, in->array_count * sizeof *grown);
        }
        in->arrays = grown;
        in->array_room = room;
    }
    in->arrays[in->array_count++] = type;
    return type;
}

const Type *resolve_array(Checker *in, const Type *element, Expr *count, Range range) {
    const Type *type = check_expr(in, count, nullptr);
    if (type == nullptr) {
        return nullptr;
    }
    Value value = {};
    if (!type_is_integer(type)) {
        complain(in, WRONG_TYPE, count->range, "the count of an array is an integer");
        return nullptr;
    }
    if (!constant_value(in->arena, count, &value)) {
        complain(in, NOT_CONSTANT, count->range, "the count of an array is a constant");
        return nullptr;
    }
    // A negative count has high bits and is too large.
    return array_type(in, element, value.bits > UINT32_MAX ? 0 : (uint32_t)value.bits, range);
}

const Type *resolve_type(Checker *in, const TypeNode *node) {
    if (node->element != nullptr) {
        const Type *element = resolve_type(in, node->element);
        return element == nullptr ? nullptr : resolve_array(in, element, node->count, node->range);
    }
    const Type *type = type_named(node->name);
    if (type != nullptr) {
        return type;
    }
    const Symbol *symbol = find_symbol(in, node->name);
    if (symbol != nullptr && symbol->kind == SYMBOL_ENUM) {
        return resolve_enum(in, symbol->as.enumeration);
    }
    if (symbol != nullptr && symbol->kind == SYMBOL_STRUCT) {
        return resolve_struct(in, symbol->as.structure);
    }
    complain(in, UNKNOWN_NAME, node->range, "the type %.*s is unknown", (int)node->name.size, node->name.at);
    return nullptr;
}

const Type *resolve_struct(Checker *in, StructDecl *decl) {
    if (decl->state == 2) {
        return decl->type.kind == TYPE_STRUCT ? &decl->type : nullptr;
    }
    if (decl->state == 1) {
        complain(in, NO_TYPE, decl->range, "the struct %.*s contains itself", (int)decl->name.size, decl->name.at);
        return nullptr;
    }
    decl->state = 1;
    uint32_t count = 0;
    for (const Param *field = decl->fields; field != nullptr; field = field->next) {
        count++;
    }
    TypeField *fields = arena_take(in->arena, count, sizeof *fields);
    bool valid = count > 0;
    if (!valid) {
        complain(in, NO_TYPE, decl->range, "a struct has one field or more");
    }
    uint32_t used = 0;
    for (const Param *field = decl->fields; field != nullptr; field = field->next) {
        const Type *type = resolve_type(in, field->type_node);
        for (uint32_t i = 0; i < used; i++) {
            if (text_equal(fields[i].name, field->name)) {
                complain(in, HIDDEN_NAME, field->range, "the field %.*s stands twice", (int)field->name.size,
                         field->name.at);
                valid = false;
            }
        }
        if (type != nullptr && type->kind == TYPE_STR) {
            complain(in, WRONG_TYPE, field->type_node->range, "a struct cannot hold a str");
            type = nullptr;
        }
        valid = valid && type != nullptr;
        fields[used++] = (TypeField){.name = field->name, .type = type};
    }
    decl->state = 2;
    decl->type = (Type){.name = decl->name, .fields = fields, .count = count};
    if (!valid) {
        return nullptr;
    }
    if (!type_lay_fields(fields, count, &decl->type.size, &decl->type.align)) {
        complain(in, NO_TYPE, decl->range, "a struct has at most 16 MiB");
        return nullptr;
    }
    decl->type.kind = TYPE_STRUCT;
    add_type(in->program, &decl->type);
    return &decl->type;
}

static bool check_variant_value(const Checker *in, const VariantDecl *variant, const TypeVariant *known, uint32_t count,
                                uint64_t value) {
    for (uint32_t i = 0; i < count; i++) {
        if (text_equal(known[i].name, variant->name)) {
            complain(in, HIDDEN_NAME, variant->range, "the variant %.*s stands twice", (int)variant->name.size,
                     variant->name.at);
            return false;
        }
        if (known[i].value == value) {
            complain(in, NO_TYPE, variant->range, "%.*s has the value of %.*s", (int)variant->name.size,
                     variant->name.at, (int)known[i].name.size, known[i].name.at);
            return false;
        }
    }
    return true;
}

const Type *resolve_enum(Checker *in, EnumDecl *decl) {
    if (decl->state == 2) {
        return decl->type.kind == TYPE_ENUM ? &decl->type : nullptr;
    }
    decl->state = 2;
    const Type *base = resolve_type(in, decl->type_node);
    if (base == nullptr) {
        return nullptr;
    }
    if (!type_is_integer(base) || decl->count == 0) {
        complain(in, base->size == 0 || !type_is_integer(base) ? WRONG_TYPE : NO_TYPE, decl->type_node->range,
                 "an enum has an integer type and one variant or more");
        return nullptr;
    }
    TypeVariant *variants = arena_take(in->arena, decl->count, sizeof *variants);
    uint32_t used = 0;
    bool valid = true;
    uint64_t next = 0;
    bool fits = true;
    for (VariantDecl *variant = decl->variants; variant != nullptr; variant = variant->next) {
        if (variant->value != nullptr) {
            Value value = {};
            if (!check_constant(in, variant->value, base, &value)) {
                return nullptr;
            }
            next = value.bits;
        } else if (!fits) {
            complain(in, OUT_OF_RANGE, variant->range, "the value after the last one does not fit the type");
            return nullptr;
        }
        valid = check_variant_value(in, variant, variants, used, next) && valid;
        variants[used++] = (TypeVariant){variant->name, next};
        const uint64_t after = wrap_integer(base, next + 1);
        fits = type_is_signed(base) ? (int64_t)after > (int64_t)next : after > next;
        next = after;
    }
    if (!valid) {
        return nullptr;
    }
    decl->type = (Type){.kind = TYPE_ENUM,
                        .size = base->size,
                        .align = base->align,
                        .name = decl->name,
                        .base = base,
                        .variants = variants,
                        .count = used};
    add_type(in->program, &decl->type);
    return &decl->type;
}

const Type *resolve_const(Checker *in, ConstDecl *decl) {
    if (decl->state == 1) {
        complain(in, NOT_CONSTANT, decl->range, "the constant %.*s uses itself", (int)decl->name.size, decl->name.at);
        return nullptr;
    }
    if (decl->state == 2) {
        return decl->type;
    }
    decl->state = 1;
    // A constant sees no local and no self, wherever its first use stands.
    const size_t locals = in->local_count;
    EntityDecl *entity = in->entity;
    in->local_count = 0;
    in->entity = nullptr;
    const Type *type = resolve_type(in, decl->type_node);
    Value *value = arena_take(in->arena, 1, sizeof *value);
    if (type != nullptr && check_constant(in, decl->value, type, value)) {
        decl->type = type;
        decl->known = value;
    }
    in->local_count = locals;
    in->entity = entity;
    decl->state = 2;
    return decl->type;
}

static void add_symbol(Checker *in, Symbol symbol, Range range) {
    if (check_new_name(in, symbol.name, range)) {
        in->symbols[in->symbol_count++] = symbol;
    }
}

static void add_symbols(Checker *in, const File *file) {
    size_t count = 0;
    for (const UseDecl *use = file->uses; use != nullptr; use = use->next) {
        count++;
    }
    for (const ConstDecl *constant = file->constants; constant != nullptr; constant = constant->next) {
        count++;
    }
    for (const EnumDecl *entry = file->enums; entry != nullptr; entry = entry->next) {
        count++;
    }
    for (const StructDecl *entry = file->structs; entry != nullptr; entry = entry->next) {
        count++;
    }
    for (const Function *function = file->functions; function != nullptr; function = function->next) {
        count++;
    }
    for (const EntityDecl *entity = file->entities; entity != nullptr; entity = entity->next) {
        count++;
    }
    in->symbols = arena_take(in->arena, count, sizeof *in->symbols);
    for (UseDecl *use = file->uses; use != nullptr; use = use->next) {
        add_symbol(in, (Symbol){SYMBOL_MODULE, use->name, {.use = use}}, use->name_range);
    }
    for (ConstDecl *constant = file->constants; constant != nullptr; constant = constant->next) {
        add_symbol(in, (Symbol){SYMBOL_CONST, constant->name, {.constant = constant}}, constant->range);
    }
    for (EnumDecl *entry = file->enums; entry != nullptr; entry = entry->next) {
        add_symbol(in, (Symbol){SYMBOL_ENUM, entry->name, {.enumeration = entry}}, entry->range);
    }
    for (StructDecl *entry = file->structs; entry != nullptr; entry = entry->next) {
        add_symbol(in, (Symbol){SYMBOL_STRUCT, entry->name, {.structure = entry}}, entry->range);
    }
    for (Function *function = file->functions; function != nullptr; function = function->next) {
        add_symbol(in, (Symbol){SYMBOL_FUNCTION, function->name, {.function = function}}, function->range);
    }
    for (EntityDecl *entity = file->entities; entity != nullptr; entity = entity->next) {
        add_symbol(in, (Symbol){SYMBOL_ENTITY, entity->name, {.entity = entity}}, entity->range);
    }
}

static void resolve_use(const Checker *in, UseDecl *use) {
    const Package *package = in->program->package;
    const HostModule *module = nullptr;
    for (size_t i = 0; i < package->request_count; i++) {
        if (text_equal(package->requests[i]->name, use->path)) {
            module = package->requests[i];
        }
    }
    if (module == nullptr) {
        bool offered = false;
        for (uint32_t i = 0; i < package->table->module_count; i++) {
            offered = offered || text_equal(package->table->modules[i].name, use->path);
        }
        complain(in, offered ? NOT_REQUESTED : NO_HOST_NAME, use->range, "%s %.*s",
                 offered ? "moa.json does not request" : "the host has no module", (int)use->path.size, use->path.at);
        return;
    }
    use->module = module;
    for (const UseDecl *other = in->program->file.uses; other != use; other = other->next) {
        if (other->module == nullptr) {
            continue;
        }
        if (other->module == module) {
            complain(in, HIDDEN_NAME, use->range, "the module %.*s is used twice", (int)use->path.size, use->path.at);
            return;
        }
        for (uint32_t i = 0; i < module->event_count; i++) {
            const Text event = module->events[i].name;
            if (module_event(other->module, event) != nullptr) {
                complain(in, SHARED_EVENT, use->range, "%.*s and %.*s both declare the event %.*s",
                         (int)other->path.size, other->path.at, (int)use->path.size, use->path.at, (int)event.size,
                         event.at);
            }
        }
    }
}

static void check_state(Checker *in, EntityDecl *entity) {
    if (entity->late_state.line != 0) {
        complain(in, BAD_STATE, entity->late_state, "an entity has one state block, which stands first");
    }
    uint32_t count = 0;
    for (const StateField *field = entity->fields; field != nullptr; field = field->next) {
        count++;
    }
    TypeField *layout = arena_take(in->arena, count, sizeof *layout);
    bool valid = true;
    uint32_t used = 0;
    for (StateField *field = entity->fields; field != nullptr; field = field->next) {
        const Type *type = resolve_type(in, field->type_node);
        for (uint32_t i = 0; i < used; i++) {
            if (text_equal(layout[i].name, field->name)) {
                complain(in, HIDDEN_NAME, field->range, "the state field %.*s stands twice", (int)field->name.size,
                         field->name.at);
                valid = false;
            }
        }
        if (type != nullptr && type_holds(type, TYPE_STR)) {
            complain(in, BAD_STATE, field->type_node->range, "a state field cannot be a str");
            type = nullptr;
        }
        Value value = {};
        valid = type != nullptr && check_constant(in, field->value, type, &value) && valid;
        field->type = type;
        layout[used++] = (TypeField){.name = field->name, .type = type != nullptr ? type : type_scalar(TYPE_NONE)};
    }
    uint32_t align = 1;
    if (valid && !type_lay_fields(layout, count, &entity->size, &align)) {
        complain(in, NO_TYPE, entity->range, "a state has at most 16 MiB");
    }
    // A field with an error gives no second error where it is used.
    for (uint32_t i = 0; i < count; i++) {
        layout[i].type = layout[i].type->kind == TYPE_NONE ? nullptr : layout[i].type;
    }
    entity->layout = layout;
    entity->field_count = count;
}

static void check_event(const Checker *in, Function *handler) {
    const HostEvent *event = nullptr;
    for (const UseDecl *use = in->program->file.uses; use != nullptr && event == nullptr; use = use->next) {
        event = use->module == nullptr ? nullptr : module_event(use->module, handler->name);
    }
    if (event == nullptr) {
        complain(in, NO_HOST_NAME, handler->range, "no used module has the event %.*s", (int)handler->name.size,
                 handler->name.at);
        return;
    }
    handler->event = event;
    uint32_t count = 0;
    bool same = true;
    for (const Param *param = handler->params; param != nullptr; param = param->next) {
        same = same && count < event->param_count &&
               (param->local.type == nullptr || param->local.type == event->params[count].type);
        count++;
    }
    if (!same || count != event->param_count) {
        Bytes wanted = {.arena = in->arena};
        for (uint32_t i = 0; i < event->param_count; i++) {
            const Text name = type_text(in->arena, event->params[i].type);
            bytes_add(&wanted, ", ", i > 0 ? 2 : 0);
            bytes_add(&wanted, name.at, name.size);
        }
        complain(in, WRONG_HANDLER, handler->range, "the event %.*s has the parameters (%.*s)", (int)handler->name.size,
                 handler->name.at, (int)wanted.size, (const char *)wanted.at);
    }
}

static void check_signature(Checker *in, Function *function) {
    for (Param *param = function->params; param != nullptr; param = param->next) {
        const Type *type = resolve_type(in, param->type_node);
        if (type != nullptr && type->kind == TYPE_STR) {
            complain(in, WRONG_TYPE, param->type_node->range, "only a host function takes a str");
            type = nullptr;
        }
        param->local = (Local){.name = param->name, .range = param->range, .type = type};
    }
    function->result = type_scalar(TYPE_NONE);
    if (function->result_node != nullptr) {
        function->result = resolve_type(in, function->result_node);
        if (function->result != nullptr && function->result->kind == TYPE_STR) {
            complain(in, WRONG_TYPE, function->result_node->range, "a function cannot return a str");
            function->result = nullptr;
        }
    }
    if (function->kind == FUNCTION_HANDLER) {
        check_event(in, function);
    }
}

// Functions and state fields of an entity share its names. Handlers have their own.
static void check_member_names(const Checker *in, const EntityDecl *entity) {
    for (const Function *function = entity->functions; function != nullptr; function = function->next) {
        if (function->kind == FUNCTION_MIGRATE) {
            continue;
        }
        bool taken = false;
        for (const StateField *field = entity->fields; field != nullptr; field = field->next) {
            taken = taken || (function->kind == FUNCTION_ENTITY && text_equal(field->name, function->name));
        }
        for (const Function *other = entity->functions; other != function; other = other->next) {
            taken = taken || (other->kind == function->kind && text_equal(other->name, function->name));
        }
        if (taken) {
            complain(in, HIDDEN_NAME, function->range, "%.*s has %.*s twice", (int)entity->name.size, entity->name.at,
                     (int)function->name.size, function->name.at);
        }
    }
}

enum { MAX_CALLS = 500 };

// Walks the calls of a function. Reports a call that leads back to an open function.
static void walk_calls(const Checker *in, Function *function, unsigned depth) {
    if (function->state != 0) {
        return;
    }
    function->state = 1;
    function->reaches_host = function->host_call != nullptr;
    for (const CallEdge *edge = function->calls; edge != nullptr; edge = edge->next) {
        if (edge->target->state == 1 || depth == MAX_CALLS) {
            complain(in, RECURSION, edge->range, "%.*s calls itself or nests deeper than 500 calls",
                     (int)edge->target->name.size, edge->target->name.at);
            continue;
        }
        walk_calls(in, edge->target, depth + 1);
        function->reaches_host = function->reaches_host || edge->target->reaches_host;
    }
    function->state = 2;
    if (function->kind == FUNCTION_MIGRATE && function->reaches_host) {
        complain(in, HOST_IN_MIGRATE, function->range, "a migrate block calls a host function");
    }
}

static void check_calls(const Checker *in, const File *file) {
    for (Function *function = file->functions; function != nullptr; function = function->next) {
        walk_calls(in, function, 0);
    }
    for (const EntityDecl *entity = file->entities; entity != nullptr; entity = entity->next) {
        for (Function *function = entity->functions; function != nullptr; function = function->next) {
            walk_calls(in, function, 0);
        }
    }
}

bool check(Program *program) {
    const File *file = &program->file;
    Checker in = {.program = program, .arena = program->arena};
    add_symbols(&in, file);
    for (UseDecl *use = file->uses; use != nullptr; use = use->next) {
        resolve_use(&in, use);
    }
    for (EnumDecl *entry = file->enums; entry != nullptr; entry = entry->next) {
        (void)resolve_enum(&in, entry);
    }
    for (StructDecl *entry = file->structs; entry != nullptr; entry = entry->next) {
        (void)resolve_struct(&in, entry);
    }
    for (ConstDecl *constant = file->constants; constant != nullptr; constant = constant->next) {
        (void)resolve_const(&in, constant);
    }
    for (Function *function = file->functions; function != nullptr; function = function->next) {
        check_signature(&in, function);
    }
    for (EntityDecl *entity = file->entities; entity != nullptr; entity = entity->next) {
        check_state(&in, entity);
        check_member_names(&in, entity);
        for (Function *function = entity->functions; function != nullptr; function = function->next) {
            check_signature(&in, function);
        }
    }
    for (Function *function = file->functions; function != nullptr; function = function->next) {
        check_body(&in, function);
    }
    for (EntityDecl *entity = file->entities; entity != nullptr; entity = entity->next) {
        for (Function *function = entity->functions; function != nullptr; function = function->next) {
            check_body(&in, function);
        }
    }
    check_calls(&in, file);
    return program->report.out->count == 0;
}
