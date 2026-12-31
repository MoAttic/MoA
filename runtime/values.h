// Values on their way between a host and a module.
#ifndef MOA_RUNTIME_VALUES_H
#define MOA_RUNTIME_VALUES_H

#include "machine.h"

#include "include/moa.h"

// Bytes that grow on the heap, since a host may live for long.
typedef struct {
    uint8_t *at;
    size_t size;
    size_t room;
} Buffer;

// Makes room for more bytes. False when there is no memory.
[[nodiscard]] bool buffer_reserve(Buffer *buffer, size_t more);
void buffer_free(Buffer *buffer);

// Gives a scalar in a slot as a value of a type.
[[nodiscard]] MoaValue value_from_slot(const Type *type, uint64_t slot);

// Gives a scalar as a slot. Integers keep the low bits of the type and a NaN becomes canonical.
[[nodiscard]] uint64_t value_to_slot(const Type *type, const MoaValue *value);

// Gives a value that stands in memory.
[[nodiscard]] MoaValue value_from_bytes(const Type *type, const uint8_t *bytes);

// Brings bytes into the one form of their value: unused bytes are 0, a bool is 0 or 1 and a NaN is
// canonical.
void settle_type(const Type *type, uint8_t *bytes);
void settle_fields(const TypeField *fields, uint32_t count, uint32_t size, uint8_t *bytes);

#endif
