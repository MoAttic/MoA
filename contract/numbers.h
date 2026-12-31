// Float bits and conversions, alike in the compiler and in the runtime.
#ifndef MOA_CONTRACT_NUMBERS_H
#define MOA_CONTRACT_NUMBERS_H

#include <stdint.h>

[[nodiscard]] uint32_t f32_bits(float value);
[[nodiscard]] uint64_t f64_bits(double value);
[[nodiscard]] float f32_of_bits(uint32_t bits);
[[nodiscard]] double f64_of_bits(uint64_t bits);

// The value, with the one canonical NaN for every NaN.
[[nodiscard]] float canonical_f32(float value);
[[nodiscard]] double canonical_f64(double value);

// Shifts right and fills with the sign.
[[nodiscard]] uint64_t shift_signed(int64_t value, unsigned count);

// Rounds toward zero and clamps to an integer of so many bits. A NaN gives 0.
[[nodiscard]] int64_t clamp_signed(double value, unsigned bits);
[[nodiscard]] uint64_t clamp_unsigned(double value, unsigned bits);

#endif
