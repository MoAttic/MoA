#include "text.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

Text text_of(const char *string) {
    return (Text){string, strlen(string)};
}

bool text_equal(Text a, Text b) {
    return a.size == b.size && (a.size == 0 || memcmp(a.at, b.at, a.size) == 0);
}

bool text_is(Text a, const char *string) {
    return text_equal(a, text_of(string));
}

Text text_copy(Arena *arena, Text text) {
    char *copy = arena_take(arena, text.size + 1, 1);
    if (text.size > 0) {
        memcpy(copy, text.at, text.size);
    }
    return (Text){copy, text.size};
}

Text text_format(Arena *arena, const char *format, ...) {
    va_list values;
    va_start(values, format);
    va_list again;
    va_copy(again, values);
    const int size = vsnprintf(nullptr, 0, format, values);
    va_end(values);
    const size_t room = size > 0 ? (size_t)size : 0;
    char *text = arena_take(arena, room + 1, 1);
    (void)vsnprintf(text, room + 1, format, again);
    va_end(again);
    return (Text){text, room};
}

bool problem_set(Problem *out, int code, const char *format, ...) {
    out->code = code;
    va_list values;
    va_start(values, format);
    (void)vsnprintf(out->text, sizeof out->text, format, values);
    va_end(values);
    return false;
}

void bytes_add(Bytes *out, const void *data, size_t size) {
    if (out->room - out->size < size) {
        const size_t room = 2 * out->room + size + 64;
        uint8_t *grown = arena_take(out->arena, room, 1);
        if (out->size > 0) {
            memcpy(grown, out->at, out->size);
        }
        out->at = grown;
        out->room = room;
    }
    if (size > 0) {
        memcpy(out->at + out->size, data, size);
        out->size += size;
    }
}

void bytes_byte(Bytes *out, unsigned value) {
    const uint8_t byte = (uint8_t)(value & 0xFFU);
    bytes_add(out, &byte, 1);
}

void bytes_unsigned(Bytes *out, uint64_t value) {
    while (value >= 0x80U) {
        bytes_byte(out, (unsigned)(value & 0x7FU) | 0x80U);
        value >>= 7U;
    }
    bytes_byte(out, (unsigned)value);
}

void bytes_signed(Bytes *out, int64_t value) {
    uint64_t rest = (uint64_t)value;
    const uint64_t fill = value < 0 ? UINT64_MAX << 57U : 0;
    for (;;) {
        const unsigned low = (unsigned)(rest & 0x7FU);
        rest = (rest >> 7U) | fill;
        const bool sign = (low & 0x40U) != 0;
        if ((rest == 0 && !sign) || (rest == UINT64_MAX && sign)) {
            bytes_byte(out, low);
            return;
        }
        bytes_byte(out, low | 0x80U);
    }
}

void bytes_fixed(Bytes *out, uint64_t value, size_t size) {
    for (size_t i = 0; i < size; i++) {
        bytes_byte(out, (unsigned)(value >> (8 * i)) & 0xFFU);
    }
}

void bytes_text(Bytes *out, Text text) {
    bytes_unsigned(out, text.size);
    bytes_add(out, text.at, text.size);
}

unsigned read_byte(Reader *in) {
    if (in->failed || in->at == in->end) {
        in->failed = true;
        return 0;
    }
    return *in->at++;
}

uint64_t read_unsigned(Reader *in, unsigned bits) {
    uint64_t value = 0;
    for (unsigned shift = 0; shift < bits; shift += 7) {
        const unsigned byte = read_byte(in);
        const unsigned left = bits - shift;
        if (left < 7 && (byte & 0x7FU) >> left != 0) {
            break;
        }
        value |= (uint64_t)(byte & 0x7FU) << shift;
        if ((byte & 0x80U) == 0) {
            return in->failed ? 0 : value;
        }
    }
    in->failed = true;
    return 0;
}

uint32_t read_u32(Reader *in) {
    return (uint32_t)read_unsigned(in, 32);
}

int64_t read_signed(Reader *in, unsigned bits) {
    uint64_t value = 0;
    for (unsigned shift = 0; shift < bits; shift += 7) {
        const unsigned byte = read_byte(in);
        const unsigned left = bits - shift;
        value |= (uint64_t)(byte & 0x7FU) << shift;
        if (left < 7) {
            // The unused bits of the last byte repeat the sign.
            const unsigned high = (byte & 0x7FU) >> (left - 1);
            if ((byte & 0x80U) != 0 || (high != 0 && high != 0x7FU >> (left - 1))) {
                break;
            }
        }
        if ((byte & 0x80U) == 0) {
            if ((byte & 0x40U) != 0 && shift + 7 < 64) {
                value |= UINT64_MAX << (shift + 7);
            }
            return in->failed ? 0 : (int64_t)value;
        }
    }
    in->failed = true;
    return 0;
}

uint64_t read_fixed(Reader *in, size_t size) {
    uint64_t value = 0;
    for (size_t i = 0; i < size; i++) {
        value |= (uint64_t)read_byte(in) << (8 * i);
    }
    return value;
}

Reader read_part(Reader *in, size_t size) {
    if (in->failed || (size_t)(in->end - in->at) < size) {
        in->failed = true;
        return (Reader){.failed = true};
    }
    const Reader part = {.at = in->at, .end = in->at + size};
    in->at += size;
    return part;
}

Text read_text(Reader *in) {
    const Reader part = read_part(in, read_u32(in));
    return part.failed ? (Text){} : (Text){(const char *)part.at, (size_t)(part.end - part.at)};
}

uint32_t read_count(Reader *in) {
    const uint32_t count = read_u32(in);
    if (!in->failed && (size_t)(in->end - in->at) < count) {
        in->failed = true;
    }
    return in->failed ? 0 : count;
}
