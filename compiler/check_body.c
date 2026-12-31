// Statements: scopes, returns, writes and the coverage of a match.
#include "check.h"

#include <string.h>

enum {
    WRONG_TYPE = 3001,
    NO_RETURN = 3003,
    DROPPED_RESULT = 3005,
    MATCH_COVERAGE = 3006,
    FIXED_VALUE = 3009,
    LOOP_WORD = 3015,
};

static bool check_block(Checker *in, const Block *block);

static void declare_local(Checker *in, const Local *local) {
    (void)check_new_name(in, local->name, local->range);
    if (in->local_count == in->local_room) {
        const size_t room = 2 * in->local_room + 32;
        const Local **grown = (const Local **)arena_take(in->arena, room, sizeof *grown);
        if (in->local_count > 0) {
            memcpy((void *)grown, (const void *)in->locals, in->local_count * sizeof *grown);
        }
        in->locals = grown;
        in->local_room = room;
    }
    in->locals[in->local_count++] = local;
}

static void check_let(Checker *in, Statement *statement) {
    if (statement->type_node != nullptr) {
        const Type *want = resolve_type(in, statement->type_node);
        if (want == nullptr) {
            (void)check_expr(in, statement->value, nullptr);
        } else {
            (void)expect(in, statement->value, want);
        }
        statement->local.type = want;
    } else {
        statement->local.type = check_expr(in, statement->value, nullptr);
    }
    const Type *type = statement->local.type;
    if (type != nullptr && (type->kind == TYPE_NONE || type_holds(type, TYPE_STR))) {
        complain(in, WRONG_TYPE, statement->value->range, "%s cannot be a local value",
                 type->kind == TYPE_NONE ? "a call without a result" : "a str");
        statement->local.type = nullptr;
    }
    declare_local(in, &statement->local);
}

static void check_writable(const Checker *in, const Expr *place) {
    const Expr *root = place;
    while (root->meaning != MEANS_STATE && (root->kind == EXPR_FIELD || root->kind == EXPR_INDEX)) {
        root = root->left;
    }
    const bool fixed = root->meaning == MEANS_CONST || (root->meaning == MEANS_LOCAL && !root->local->changes);
    if (fixed) {
        complain(in, FIXED_VALUE, place->range, "%.*s cannot change, only a var and a state field can",
                 (int)root->path.first.size, root->path.first.at);
    }
}

static void check_assign(Checker *in, const Statement *statement) {
    const Type *type = check_expr(in, statement->place, nullptr);
    if (type == nullptr) {
        (void)check_expr(in, statement->value, nullptr);
        return;
    }
    check_writable(in, statement->place);
    const TokenKind op = statement->op;
    const bool any = op == MARK_ADD_SET || op == MARK_SUB_SET || op == MARK_MUL_SET || op == MARK_DIV_SET;
    if (op != MARK_SET && !(any ? type_is_number(type) : type_is_integer(type))) {
        const Text name = type_text(in->arena, type);
        complain(in, WRONG_TYPE, statement->range, "the operator does not take %.*s", (int)name.size, name.at);
    }
    (void)expect(in, statement->value, type);
}

static bool check_if(Checker *in, const Statement *statement) {
    (void)expect(in, statement->value, type_scalar(TYPE_BOOL));
    const bool first = check_block(in, statement->block);
    const Statement *other = statement->otherwise;
    if (other == nullptr) {
        return false;
    }
    const bool second = other->kind == STATEMENT_IF ? check_if(in, other) : check_block(in, other->block);
    return first && second;
}

static void check_pattern(Checker *in, Pattern *pattern, const Type *type, const Arm *arms) {
    if (!expect(in, pattern->value, type)) {
        return;
    }
    if (pattern->value->kind == EXPR_PATH && pattern->value->meaning != MEANS_VARIANT) {
        complain(in, WRONG_TYPE, pattern->range, "a pattern is a variant, an integer, true or false");
        return;
    }
    Value value = {};
    (void)constant_value(in->arena, pattern->value, &value);
    pattern->bits = value.bits;
    for (const Arm *arm = arms; arm != nullptr; arm = arm->next) {
        for (const Pattern *other = arm->patterns; other != nullptr; other = other->next) {
            if (other == pattern) {
                return;
            }
            if (other->value->type == type && other->bits == value.bits) {
                complain(in, MATCH_COVERAGE, pattern->range, "the match has this value already");
                return;
            }
        }
    }
}

// How many values a type has, or 0 when that is more than a match can list.
static uint64_t count_values(const Type *type) {
    if (type->kind == TYPE_ENUM) {
        return type->count;
    }
    if (type->kind == TYPE_BOOL) {
        return 2;
    }
    return type->size <= 2 ? 1ULL << (8 * type->size) : 0;
}

static bool check_match(Checker *in, const Statement *statement) {
    const Type *type = check_expr(in, statement->value, nullptr);
    if (type != nullptr && !type_is_integer(type) && type->kind != TYPE_BOOL && type->kind != TYPE_ENUM) {
        const Text name = type_text(in->arena, type);
        complain(in, WRONG_TYPE, statement->value->range, "a match takes an integer, a bool or an enum, found %.*s",
                 (int)name.size, name.at);
        type = nullptr;
    }
    bool returns = statement->arms != nullptr;
    bool rest = false;
    uint64_t count = 0;
    for (const Arm *arm = statement->arms; arm != nullptr; arm = arm->next) {
        for (Pattern *pattern = arm->patterns; type != nullptr && pattern != nullptr; pattern = pattern->next) {
            check_pattern(in, pattern, type, statement->arms);
            count++;
        }
        if (arm->patterns == nullptr) {
            rest = true;
            if (arm->next != nullptr) {
                complain(in, MATCH_COVERAGE, arm->range, "else is the last arm");
            }
        }
        returns = check_block(in, arm->block) && returns;
    }
    if (type != nullptr && !rest && count != count_values(type)) {
        complain(in, MATCH_COVERAGE, statement->value->range, "the match does not cover every value and has no else");
    }
    return returns;
}

static void check_loop(Checker *in, const Block *block) {
    in->loops++;
    (void)check_block(in, block);
    in->loops--;
}

static void check_for(Checker *in, Statement *statement) {
    const Type *type = check_pair(in, statement->value, statement->bound, nullptr);
    if (type != nullptr && !type_is_integer(type)) {
        const Text name = type_text(in->arena, type);
        complain(in, WRONG_TYPE, statement->value->range, "a range has integer bounds, found %.*s", (int)name.size,
                 name.at);
        type = nullptr;
    }
    statement->local.type = type;
    const size_t outside = in->local_count;
    declare_local(in, &statement->local);
    check_loop(in, statement->block);
    in->local_count = outside;
}

static void check_return(Checker *in, const Statement *statement) {
    const Type *want = in->function->result;
    if (statement->value == nullptr) {
        if (want != nullptr && want->kind != TYPE_NONE) {
            complain(in, WRONG_TYPE, statement->range, "the function returns a value");
        }
    } else if (want == nullptr) {
        (void)check_expr(in, statement->value, nullptr);
    } else if (want->kind == TYPE_NONE) {
        complain(in, WRONG_TYPE, statement->value->range, "nothing takes a returned value here");
    } else {
        (void)expect(in, statement->value, want);
    }
}

// True when no path goes on after the statement.
static bool check_statement(Checker *in, Statement *statement) {
    switch (statement->kind) {
    case STATEMENT_LET:
        check_let(in, statement);
        return false;
    case STATEMENT_ASSIGN:
        check_assign(in, statement);
        return false;
    case STATEMENT_CALL: {
        const Type *type = check_expr(in, statement->value, nullptr);
        if (type != nullptr && type->kind != TYPE_NONE) {
            complain(in, DROPPED_RESULT, statement->range, "the result is dropped, write let unused = ...");
        }
        return false;
    }
    case STATEMENT_IF:
        return check_if(in, statement);
    case STATEMENT_MATCH:
        return check_match(in, statement);
    case STATEMENT_WHILE:
        (void)expect(in, statement->value, type_scalar(TYPE_BOOL));
        check_loop(in, statement->block);
        return false;
    case STATEMENT_FOR:
        check_for(in, statement);
        return false;
    case STATEMENT_RETURN:
        check_return(in, statement);
        return true;
    case STATEMENT_BLOCK:
        return check_block(in, statement->block);
    default: // break and continue
        if (in->loops == 0) {
            complain(in, LOOP_WORD, statement->range, "break and continue stand in a loop");
        }
        return false;
    }
}

static bool check_block(Checker *in, const Block *block) {
    const size_t outside = in->local_count;
    bool returns = false;
    for (Statement *statement = block->first; statement != nullptr; statement = statement->next) {
        returns = check_statement(in, statement) || returns;
    }
    in->local_count = outside;
    return returns;
}

void check_body(Checker *in, Function *function) {
    in->function = function;
    in->entity = function->entity;
    in->local_count = 0;
    in->loops = 0;
    for (const Param *param = function->params; param != nullptr; param = param->next) {
        declare_local(in, &param->local);
    }
    const bool returns = check_block(in, function->body);
    if (!returns && function->result != nullptr && function->result->kind != TYPE_NONE) {
        complain(in, NO_RETURN, function->range, "a path of %.*s ends without a return", (int)function->name.size,
                 function->name.at);
    }
    in->function = nullptr;
    in->entity = nullptr;
}
