#include "arena.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

struct ArenaBlock {
    ArenaBlock *next;
    max_align_t data[];
};

void *arena_take(Arena *arena, size_t count, size_t size) {
    ArenaBlock *block = nullptr;
    if (size == 0 || count <= (SIZE_MAX - sizeof *block) / size) {
        block = calloc(1, sizeof *block + count * size);
    }
    if (block == nullptr) {
        (void)fputs("moa_grammar: out of memory\n", stderr);
        abort();
    }
    block->next = arena->blocks;
    arena->blocks = block;
    return block->data;
}

void arena_free(Arena *arena) {
    while (arena->blocks != nullptr) {
        ArenaBlock *block = arena->blocks;
        arena->blocks = block->next;
        free(block);
    }
}
