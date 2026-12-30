// Memory that lives as long as one run of the program and is freed at once.
#ifndef MOA_GRAMMAR_ARENA_H
#define MOA_GRAMMAR_ARENA_H

#include <stddef.h>

typedef struct ArenaBlock ArenaBlock;

typedef struct {
    ArenaBlock *blocks;
} Arena;

// Returns zeroed memory for count values of a size. Ends the program when there is none.
[[nodiscard]] void *arena_take(Arena *arena, size_t count, size_t size);

void arena_free(Arena *arena);

#endif
