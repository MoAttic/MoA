// Finds what a migrate block assigns on every path. A set has a bool for each state field.
#include "check.h"

#include <string.h>

typedef struct {
    Arena *arena;
    const EntityDecl *entity;
    bool *returned; // what every return so far had assigned
} Walk;

static void walk_block(const Walk *walk, const Block *block, bool *set);

static bool *new_set(const Walk *walk) {
    return arena_take(walk->arena, (size_t)walk->entity->field_count + 1, sizeof(bool));
}

static void fill(const Walk *walk, bool *set) {
    for (uint32_t i = 0; i < walk->entity->field_count; i++) {
        set[i] = true;
    }
}

static bool *full_set(const Walk *walk) {
    bool *set = new_set(walk);
    fill(walk, set);
    return set;
}

static bool *copy_set(const Walk *walk, const bool *from) {
    bool *set = new_set(walk);
    memcpy(set, from, walk->entity->field_count);
    return set;
}

// Keeps what both paths assigned.
static void join(const Walk *walk, bool *into, const bool *other) {
    for (uint32_t i = 0; i < walk->entity->field_count; i++) {
        into[i] = into[i] && other[i];
    }
}

static void walk_branch(const Walk *walk, const Block *block, const bool *before, bool *joined) {
    bool *set = copy_set(walk, before);
    walk_block(walk, block, set);
    join(walk, joined, set);
}

static void walk_if(const Walk *walk, const Statement *statement, bool *set) {
    bool *joined = full_set(walk);
    const Statement *link = statement;
    for (; link != nullptr && link->kind == STATEMENT_IF; link = link->otherwise) {
        walk_branch(walk, link->block, set, joined);
    }
    if (link == nullptr) {
        join(walk, joined, set);
    } else {
        walk_branch(walk, link->block, set, joined);
    }
    memcpy(set, joined, walk->entity->field_count);
}

// The checker made sure that one arm runs.
static void walk_match(const Walk *walk, const Statement *statement, bool *set) {
    bool *joined = full_set(walk);
    for (const Arm *arm = statement->arms; arm != nullptr; arm = arm->next) {
        walk_branch(walk, arm->block, set, joined);
    }
    memcpy(set, joined, walk->entity->field_count);
}

static void walk_statement(const Walk *walk, const Statement *statement, bool *set) {
    switch (statement->kind) {
    case STATEMENT_ASSIGN:
        // A write to a part of a field and an operator such as += keep some of the old value.
        if (statement->op == MARK_SET && statement->place->meaning == MEANS_STATE) {
            set[statement->place->field - walk->entity->layout] = true;
        }
        break;
    case STATEMENT_IF:
        walk_if(walk, statement, set);
        break;
    case STATEMENT_MATCH:
        walk_match(walk, statement, set);
        break;
    case STATEMENT_WHILE:
    case STATEMENT_FOR:
        // The body may not run, but a return in it ends the block.
        walk_block(walk, statement->block, copy_set(walk, set));
        break;
    case STATEMENT_RETURN:
        join(walk, walk->returned, set);
        fill(walk, set); // no path goes on from here
        break;
    case STATEMENT_BREAK:
    case STATEMENT_CONTINUE:
        fill(walk, set);
        break;
    case STATEMENT_BLOCK:
        walk_block(walk, statement->block, set);
        break;
    default:
        break;
    }
}

static void walk_block(const Walk *walk, const Block *block, bool *set) {
    for (const Statement *statement = block->first; statement != nullptr; statement = statement->next) {
        walk_statement(walk, statement, set);
    }
}

const uint32_t *assigned_fields(Arena *arena, const Function *block, uint32_t *count) {
    Walk walk = {.arena = arena, .entity = block->entity};
    walk.returned = full_set(&walk);
    bool *set = new_set(&walk);
    walk_block(&walk, block->body, set);
    join(&walk, set, walk.returned);
    uint32_t *fields = arena_take(arena, walk.entity->field_count, sizeof *fields);
    *count = 0;
    for (uint32_t i = 0; i < walk.entity->field_count; i++) {
        if (set[i]) {
            fields[(*count)++] = i;
        }
    }
    return fields;
}
