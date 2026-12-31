// Text with a length, growing bytes, reading of untrusted bytes, and the reason of a refusal.
#ifndef MOA_CONTRACT_TEXT_H
#define MOA_CONTRACT_TEXT_H

#include "arena.h"

#include <stdint.h>

typedef struct {
    const char *at;
    size_t size;
} Text;

// Why something was refused. The code is one of docs/specification/MoaConformance.md.
typedef struct {
    int code;
    char text[240];
} Problem;

[[nodiscard]] Text text_of(const char *string);
[[nodiscard]] bool text_equal(Text a, Text b);
[[nodiscard]] bool text_is(Text a, const char *string);

// A copy in the arena, with a zero byte after it.
[[nodiscard]] Text text_copy(Arena *arena, Text text);

[[nodiscard, gnu::format(printf, 2, 3)]] Text text_format(Arena *arena, const char *format, ...);

// Fills a problem and returns false, so a caller can return it at once.
[[gnu::format(printf, 3, 4)]] bool problem_set(Problem *out, int code, const char *format, ...);

typedef struct {
    Arena *arena;
    uint8_t *at;
    size_t size;
    size_t room;
} Bytes;

void bytes_add(Bytes *out, const void *data, size_t size);
void bytes_byte(Bytes *out, unsigned value);
void bytes_unsigned(Bytes *out, uint64_t value); // LEB128
void bytes_signed(Bytes *out, int64_t value);    // LEB128
void bytes_fixed(Bytes *out, uint64_t value, size_t size);
void bytes_text(Bytes *out, Text text); // its size, then its bytes

// Reads bytes that nobody checked. A read past the end sets failed and gives zero.
typedef struct {
    const uint8_t *at;
    const uint8_t *end;
    bool failed;
} Reader;

[[nodiscard]] unsigned read_byte(Reader *in);
[[nodiscard]] uint32_t read_u32(Reader *in);
[[nodiscard]] uint64_t read_unsigned(Reader *in, unsigned bits);
[[nodiscard]] int64_t read_signed(Reader *in, unsigned bits);
[[nodiscard]] uint64_t read_fixed(Reader *in, size_t size);
[[nodiscard]] Text read_text(Reader *in);

// A count of things that take one byte or more each, so a short input cannot ask for much memory.
[[nodiscard]] uint32_t read_count(Reader *in);

// The next bytes as a reader of their own.
[[nodiscard]] Reader read_part(Reader *in, size_t size);

#endif
