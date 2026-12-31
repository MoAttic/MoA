// Types of expressions.
#include "check.h"

enum {
    WRONG_TYPE = 3001,
    OUT_OF_RANGE = 3002,
    UNKNOWN_NAME = 3007,
    WRONG_INDEX = 3011,
    NOT_CONSTANT = 3012,
    NO_HOST_NAME = 4001,
};

static Text show(const Checker *in, const Type *type) {
    return type_text(in->arena, type);
}

static const Type *mismatch(const Checker *in, Range range, const Type *want, const Type *found) {
    const Text wanted = show(in, want);
    const Text given = show(in, found);
    complain(in, WRONG_TYPE, range, "expected %.*s, found %.*s", (int)wanted.size, wanted.at, (int)given.size,
             given.at);
    return nullptr;
}

bool expect(Checker *in, Expr *expr, const Type *want) {
    const Type *found = check_expr(in, expr, want);
    if (found != nullptr && found != want) {
        (void)mismatch(in, expr->range, want, found);
    }
    return found == want;
}

bool check_constant(Checker *in, Expr *expr, const Type *want, Value *out) {
    if (!expect(in, expr, want)) {
        return false;
    }
    if (!constant_value(in->arena, expr, out)) {
        complain(in, NOT_CONSTANT, expr->range, "this is no constant expression or divides by zero");
        return false;
    }
    return true;
}

// True for an expression of literals alone, which takes its type from its place.
static bool is_untyped(const Expr *expr) {
    switch (expr->kind) {
    case EXPR_INT:
    case EXPR_FLOAT:
        return true;
    case EXPR_UNARY:
        return expr->op != MARK_NOT && is_untyped(expr->left);
    case EXPR_BINARY:
        return (expr->op == MARK_SHL || expr->op == MARK_SHR || (expr->op >= MARK_ADD && expr->op <= MARK_BIT_XOR)) &&
               is_untyped(expr->left) && is_untyped(expr->right);
    default:
        return false;
    }
}

const Type *check_pair(Checker *in, Expr *left, Expr *right, const Type *want) {
    const Type *a = nullptr;
    const Type *b = nullptr;
    if (is_untyped(left) && !is_untyped(right)) {
        b = check_expr(in, right, want);
        a = check_expr(in, left, b != nullptr ? b : want);
    } else {
        a = check_expr(in, left, want);
        b = check_expr(in, right, a != nullptr ? a : want);
    }
    if (a == nullptr || b == nullptr) {
        return nullptr;
    }
    return a == b ? a : mismatch(in, right->range, a, b);
}

static const Type *check_integer(const Checker *in, const Expr *expr, const Type *want) {
    const Type *type = type_scalar(TYPE_I32);
    if (want != nullptr && type_is_number(want)) {
        type = want;
    }
    if (type_is_float(type)) {
        complain(in, WRONG_TYPE, expr->range, "an integer is no %s, write it with a point",
                 type->kind == TYPE_F32 ? "f32" : "f64");
        return nullptr;
    }
    const unsigned width = 8 * type->size;
    uint64_t most = UINT64_MAX >> (64 - width);
    if (type_is_signed(type)) {
        most = (most >> 1U) + (expr->negative ? 1 : 0);
    } else if (expr->negative) {
        most = 0;
    }
    if (expr->too_large || expr->number > most) {
        const Text name = show(in, type);
        complain(in, OUT_OF_RANGE, expr->range, "the number does not fit %.*s", (int)name.size, name.at);
        return nullptr;
    }
    return type;
}

static const Type *check_float(const Checker *in, const Expr *expr, const Type *want) {
    const Type *type = want != nullptr && type_is_number(want) ? want : type_scalar(TYPE_F32);
    if (!type_is_float(type)) {
        return mismatch(in, expr->range, type, type_scalar(TYPE_F32));
    }
    uint64_t bits = 0;
    if (!read_float(in->arena, expr->text, type, &bits)) {
        complain(in, OUT_OF_RANGE, expr->range, "the number does not fit its float type");
        return nullptr;
    }
    return type;
}

static const Type *unknown(const Checker *in, Range range, Text name) {
    complain(in, UNKNOWN_NAME, range, "the name %.*s is unknown", (int)name.size, name.at);
    return nullptr;
}

static const Type *check_variant(Checker *in, Expr *expr, EnumDecl *decl) {
    const Type *type = resolve_enum(in, decl);
    if (type == nullptr) {
        return nullptr;
    }
    for (uint32_t i = 0; i < type->count; i++) {
        if (text_equal(type->variants[i].name, expr->path.second)) {
            expr->meaning = MEANS_VARIANT;
            expr->variant = type->variants[i].value;
            return type;
        }
    }
    return unknown(in, expr->path.range, expr->path.second);
}

static const Type *check_path(Checker *in, Expr *expr) {
    const Path *path = &expr->path;
    const Symbol *symbol = find_symbol(in, path->first);
    if (path->count == 1) {
        for (size_t i = in->local_count; i > 0; i--) {
            if (text_equal(in->locals[i - 1]->name, path->first)) {
                expr->meaning = MEANS_LOCAL;
                expr->local = in->locals[i - 1];
                return expr->local->type;
            }
        }
        if (symbol != nullptr && symbol->kind == SYMBOL_CONST) {
            expr->meaning = MEANS_CONST;
            expr->constant = symbol->as.constant;
            return resolve_const(in, symbol->as.constant);
        }
    } else if (path->count == 2 && symbol != nullptr && symbol->kind == SYMBOL_ENUM) {
        return check_variant(in, expr, symbol->as.enumeration);
    }
    if (symbol == nullptr && find_builtin(path->first) == BUILTIN_NONE) {
        return unknown(in, path->range, path->first);
    }
    complain(in, WRONG_TYPE, path->range, "%.*s is no value", (int)path->first.size, path->first.at);
    return nullptr;
}

static const Type *check_struct(Checker *in, Expr *expr, const Type *type) {
    bool valid = type != nullptr;
    expr->meaning = MEANS_STRUCT;
    for (Expr *arg = expr->args; arg != nullptr; arg = arg->next) {
        const TypeField *field = nullptr;
        for (uint32_t i = 0; type != nullptr && i < type->count; i++) {
            if (text_equal(type->fields[i].name, arg->arg_name)) {
                field = &type->fields[i];
            }
        }
        for (const Expr *other = expr->args; field != nullptr && other != arg; other = other->next) {
            if (other->target == field) {
                complain(in, WRONG_TYPE, arg->arg_range, "the field %.*s stands twice", (int)field->name.size,
                         field->name.at);
                valid = false;
            }
        }
        if (field == nullptr) {
            if (type != nullptr) {
                complain(in, arg->arg_name.size == 0 ? WRONG_TYPE : UNKNOWN_NAME, arg->arg_range,
                         "a struct value names each of its fields");
            }
            (void)check_expr(in, arg, nullptr);
            valid = false;
            continue;
        }
        arg->target = field;
        valid = expect(in, arg, field->type) && valid;
    }
    if (valid && expr->arg_count != type->count) {
        complain(in, WRONG_TYPE, expr->range, "the struct %.*s has %u fields and %zu are given", (int)type->name.size,
                 type->name.at, type->count, expr->arg_count);
        return nullptr;
    }
    return valid ? type : nullptr;
}

static bool check_unnamed(const Checker *in, const Expr *call) {
    for (const Expr *arg = call->args; arg != nullptr; arg = arg->next) {
        if (arg->arg_name.size > 0) {
            complain(in, WRONG_TYPE, arg->arg_range, "an argument of a function has no name");
            return false;
        }
    }
    return true;
}

static bool check_count(const Checker *in, const Expr *call, size_t count) {
    if (call->arg_count != count) {
        complain(in, WRONG_TYPE, call->range, "the function takes %zu arguments and %zu are given", count,
                 call->arg_count);
    }
    return call->arg_count == count && check_unnamed(in, call);
}

static void add_call(Checker *in, Function *target, Range range) {
    if (in->function == nullptr) {
        return;
    }
    CallEdge *edge = arena_take(in->arena, 1, sizeof *edge);
    *edge = (CallEdge){target, range, in->function->calls};
    in->function->calls = edge;
}

static const Type *check_function(Checker *in, Expr *expr, Function *function) {
    expr->meaning = MEANS_FUNCTION;
    expr->function = function;
    size_t count = 0;
    for (const Param *param = function->params; param != nullptr; param = param->next) {
        count++;
    }
    add_call(in, function, expr->range);
    if (!check_count(in, expr, count)) {
        return nullptr;
    }
    const Param *param = function->params;
    for (Expr *arg = expr->args; arg != nullptr; arg = arg->next, param = param->next) {
        if (param->local.type == nullptr) {
            (void)check_expr(in, arg, nullptr);
        } else {
            (void)expect(in, arg, param->local.type);
        }
    }
    return function->result;
}

static const Type *check_host(Checker *in, Expr *expr, const HostModule *module) {
    const HostFunction *function = module_function(module, expr->path.second);
    const Type *type = module_struct(module, expr->path.second);
    if (type != nullptr) {
        return check_struct(in, expr, type);
    }
    if (function == nullptr) {
        complain(in, NO_HOST_NAME, expr->path.range, "%.*s has no function %.*s", (int)module->versioned.size,
                 module->versioned.at, (int)expr->path.second.size, expr->path.second.at);
        return nullptr;
    }
    expr->meaning = MEANS_HOST;
    expr->host = function;
    if (in->function != nullptr) {
        in->function->host_call = function;
    }
    if (!check_count(in, expr, function->param_count)) {
        return nullptr;
    }
    uint32_t next = 0;
    for (Expr *arg = expr->args; arg != nullptr; arg = arg->next) {
        const Type *want = function->params[next++].type;
        add_type(in->program, want);
        (void)expect(in, arg, want);
    }
    add_type(in->program, function->result);
    return function->result;
}

static const Type *check_builtin(Checker *in, Expr *expr, Builtin builtin) {
    expr->meaning = MEANS_BUILTIN;
    expr->builtin = builtin;
    const bool two = builtin == BUILTIN_MIN || builtin == BUILTIN_MAX;
    if (!check_count(in, expr, two ? 2 : 1)) {
        return nullptr;
    }
    Expr *arg = expr->args;
    const Type *want = expr->type; // the type that the place asks for
    if (builtin == BUILTIN_LEN) {
        const Type *type = check_expr(in, arg, nullptr);
        if (type != nullptr && type->kind != TYPE_ARRAY) {
            const Text name = show(in, type);
            complain(in, WRONG_TYPE, arg->range, "len takes an array, found %.*s", (int)name.size, name.at);
            return nullptr;
        }
        return type == nullptr ? nullptr : type_scalar(TYPE_I32);
    }
    const Type *type = two ? check_pair(in, arg, arg->next, want) : check_expr(in, arg, want);
    const bool valid = type == nullptr || (two || builtin == BUILTIN_ABS ? type_is_number(type) : type_is_float(type));
    if (!valid) {
        const Text name = show(in, type);
        complain(in, WRONG_TYPE, arg->range, "%.*s does not take %.*s", (int)expr->path.first.size, expr->path.first.at,
                 (int)name.size, name.at);
    }
    return valid ? type : nullptr;
}

static const Type *check_call(Checker *in, Expr *expr) {
    const Path *path = &expr->path;
    if (expr->on_self) {
        Function *found = in->entity == nullptr ? nullptr : in->entity->functions;
        while (found != nullptr && (found->kind != FUNCTION_ENTITY || !text_equal(found->name, path->first))) {
            found = found->next;
        }
        return found == nullptr ? unknown(in, path->range, path->first) : check_function(in, expr, found);
    }
    const Symbol *symbol = find_symbol(in, path->first);
    if (path->count == 1) {
        const Builtin builtin = find_builtin(path->first);
        if (builtin != BUILTIN_NONE) {
            return check_builtin(in, expr, builtin);
        }
        if (symbol != nullptr && symbol->kind == SYMBOL_FUNCTION) {
            return check_function(in, expr, symbol->as.function);
        }
        if (symbol != nullptr && symbol->kind == SYMBOL_STRUCT) {
            return check_struct(in, expr, resolve_struct(in, symbol->as.structure));
        }
    } else if (path->count == 2 && symbol != nullptr && symbol->kind == SYMBOL_MODULE) {
        // A use that was refused has no module, and its error is reported.
        return symbol->as.use->module == nullptr ? nullptr : check_host(in, expr, symbol->as.use->module);
    }
    if (symbol == nullptr) {
        return unknown(in, path->range, path->first);
    }
    complain(in, WRONG_TYPE, path->range, "%.*s cannot be called like this", (int)path->first.size, path->first.at);
    return nullptr;
}

static const Type *check_list(Checker *in, Expr *expr, const Type *want) {
    const Type *element = want != nullptr && want->kind == TYPE_ARRAY ? want->element : nullptr;
    if (element == nullptr) {
        // The first element that is more than literals gives the type of the others.
        Expr *first = expr->args;
        while (first != nullptr && is_untyped(first)) {
            first = first->next;
        }
        first = first != nullptr ? first : expr->args;
        if (first == nullptr) {
            return nullptr; // the grammar gives a list one element or more
        }
        element = check_expr(in, first, nullptr);
        if (element == nullptr) {
            return nullptr;
        }
        for (Expr *arg = expr->args; arg != nullptr; arg = arg->next) {
            if (arg != first && !expect(in, arg, element)) {
                return nullptr;
            }
        }
    } else {
        bool valid = true;
        for (Expr *arg = expr->args; arg != nullptr; arg = arg->next) {
            valid = expect(in, arg, element) && valid;
        }
        if (!valid) {
            return nullptr;
        }
    }
    return array_type(in, element, (uint32_t)expr->arg_count, expr->range);
}

static const Type *check_repeat(Checker *in, Expr *expr, const Type *want) {
    const Type *element =
        check_expr(in, expr->left, want != nullptr && want->kind == TYPE_ARRAY ? want->element : nullptr);
    return element == nullptr ? nullptr : resolve_array(in, element, expr->right, expr->range);
}

static const Type *check_unary(Checker *in, const Expr *expr, const Type *want) {
    const Type *type = check_expr(in, expr->left, want);
    if (type == nullptr) {
        return nullptr;
    }
    const bool valid = (expr->op == MARK_NOT && type->kind == TYPE_BOOL) ||
                       (expr->op == MARK_SUB && type_is_number(type)) ||
                       (expr->op == MARK_BIT_NOT && type_is_integer(type));
    if (!valid) {
        const Text name = show(in, type);
        complain(in, WRONG_TYPE, expr->range, "the operator does not take %.*s", (int)name.size, name.at);
    }
    return valid ? type : nullptr;
}

static const Type *check_binary(Checker *in, const Expr *expr, const Type *want) {
    const Type *boolean = type_scalar(TYPE_BOOL);
    const TokenKind op = expr->op;
    if (op == MARK_AND || op == MARK_OR) {
        const bool left = expect(in, expr->left, boolean);
        return expect(in, expr->right, boolean) && left ? boolean : nullptr;
    }
    const bool equality = op == MARK_EQUAL || op == MARK_UNEQUAL;
    const bool order = op == MARK_LESS || op == MARK_LESS_EQUAL || op == MARK_GREATER || op == MARK_GREATER_EQUAL;
    const Type *type = check_pair(in, expr->left, expr->right, equality || order ? nullptr : want);
    if (type == nullptr) {
        return nullptr;
    }
    bool valid = type_is_integer(type);
    if (equality) {
        valid = type->kind != TYPE_NONE && type->kind != TYPE_STR;
    } else if (order || op == MARK_ADD || op == MARK_SUB || op == MARK_MUL || op == MARK_DIV) {
        valid = type_is_number(type);
    }
    if (!valid) {
        const Text name = show(in, type);
        complain(in, WRONG_TYPE, expr->range, "the operator does not take %.*s", (int)name.size, name.at);
        return nullptr;
    }
    return equality || order ? boolean : type;
}

static const Type *check_cast(Checker *in, const Expr *expr) {
    const Type *to = resolve_type(in, expr->type_node);
    const Type *from = check_expr(in, expr->left, nullptr);
    if (to == nullptr || from == nullptr) {
        return nullptr;
    }
    if (!(type_is_number(from) && type_is_number(to)) && !(from->kind == TYPE_ENUM && type_is_integer(to))) {
        const Text name = show(in, from);
        const Text target = show(in, to);
        complain(in, WRONG_TYPE, expr->range, "%.*s does not convert to %.*s", (int)name.size, name.at,
                 (int)target.size, target.at);
        return nullptr;
    }
    return to;
}

static const Type *check_field(Checker *in, Expr *expr) {
    if (expr->left->kind == EXPR_SELF) {
        for (uint32_t i = 0; in->entity != nullptr && i < in->entity->field_count; i++) {
            if (text_equal(in->entity->layout[i].name, expr->text)) {
                expr->meaning = MEANS_STATE;
                expr->field = &in->entity->layout[i];
                return expr->field->type;
            }
        }
        return unknown(in, expr->range, expr->text);
    }
    const Type *base = check_expr(in, expr->left, nullptr);
    if (base == nullptr) {
        return nullptr;
    }
    for (uint32_t i = 0; base->kind == TYPE_STRUCT && i < base->count; i++) {
        if (text_equal(base->fields[i].name, expr->text)) {
            expr->field = &base->fields[i];
            return expr->field->type;
        }
    }
    const Text name = show(in, base);
    complain(in, base->kind == TYPE_STRUCT ? UNKNOWN_NAME : WRONG_TYPE, expr->range, "%.*s has no field %.*s",
             (int)name.size, name.at, (int)expr->text.size, expr->text.at);
    return nullptr;
}

static const Type *check_index(Checker *in, const Expr *expr) {
    const Type *base = check_expr(in, expr->left, nullptr);
    const Type *index = check_expr(in, expr->right, nullptr);
    if (base == nullptr || index == nullptr) {
        return nullptr;
    }
    if (base->kind != TYPE_ARRAY || !type_is_integer(index)) {
        const Text name = show(in, base->kind != TYPE_ARRAY ? base : index);
        complain(in, WRONG_TYPE, expr->range, "%s, found %.*s",
                 base->kind != TYPE_ARRAY ? "only an array has an index" : "an index is an integer", (int)name.size,
                 name.at);
        return nullptr;
    }
    Value value = {};
    // A negative value has high bits, so it is outside too.
    if (constant_value(in->arena, expr->right, &value) && value.bits >= base->count) {
        complain(in, WRONG_INDEX, expr->right->range, "the index is outside the %u elements of the array", base->count);
        return nullptr;
    }
    return base->element;
}

const Type *check_expr(Checker *in, Expr *expr, const Type *want) {
    const Type *type = nullptr;
    switch (expr->kind) {
    case EXPR_INT:
        type = check_integer(in, expr, want);
        break;
    case EXPR_FLOAT:
        type = check_float(in, expr, want);
        break;
    case EXPR_STRING:
        type = type_scalar(TYPE_STR);
        break;
    case EXPR_BOOL:
        type = type_scalar(TYPE_BOOL);
        break;
    case EXPR_SELF:
        if (in->entity == nullptr) {
            type = unknown(in, expr->range, text_of("self"));
        } else {
            type = type_scalar(TYPE_ENTITY);
        }
        break;
    case EXPR_PATH:
        type = check_path(in, expr);
        break;
    case EXPR_CALL:
        expr->type = want;
        type = check_call(in, expr);
        break;
    case EXPR_LIST:
        type = check_list(in, expr, want);
        break;
    case EXPR_REPEAT:
        type = check_repeat(in, expr, want);
        break;
    case EXPR_UNARY:
        type = check_unary(in, expr, want);
        break;
    case EXPR_BINARY:
        type = check_binary(in, expr, want);
        break;
    case EXPR_CAST:
        type = check_cast(in, expr);
        break;
    case EXPR_FIELD:
        type = check_field(in, expr);
        break;
    case EXPR_INDEX:
        type = check_index(in, expr);
        break;
    }
    expr->type = type;
    return type;
}
