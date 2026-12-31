#include "arena.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

struct ArenaBlock {
    ArenaBlock *next;
    size_t used;
    size_t size;
    max_align_t data[];
};

enum { BLOCK_BYTES = 16384 };

void *arena_take(Arena *arena, size_t count, size_t size) {
    ArenaBlock *block = arena->blocks;
    const bool fits = size == 0 || count <= (SIZE_MAX / 2 - sizeof *block) / size;
    // Every piece starts at the strictest alignment.
    const size_t unit = sizeof(max_align_t);
    const size_t bytes = fits ? (count * size + unit - 1) / unit * unit : 0;
    if (fits && block != nullptr && block->size - block->used >= bytes) {
        void *piece = (char *)block->data + block->used;
        block->used += bytes;
        return piece;
    }
    const size_t room = bytes > BLOCK_BYTES ? bytes : BLOCK_BYTES;
    block = fits ? calloc(1, sizeof *block + room) : nullptr;
    if (block == nullptr) {
        (void)fputs("moa: out of memory\n", stderr);
        abort();
    }
    *block = (ArenaBlock){.next = arena->blocks, .used = bytes, .size = room};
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
