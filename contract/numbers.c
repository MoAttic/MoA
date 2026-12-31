#include "numbers.h"

#include <float.h>
#include <math.h>
#include <string.h>

#ifdef __FAST_MATH__
#error "MoA needs IEEE 754 floats. Build it without fast math."
#endif
static_assert(FLT_EVAL_METHOD == 0, "MoA needs floats without extra precision");
static_assert(sizeof(float) == 4 && sizeof(double) == 8);

uint32_t f32_bits(float value) {
    uint32_t bits = 0;
    memcpy(&bits, &value, sizeof bits);
    return bits;
}

uint64_t f64_bits(double value) {
    uint64_t bits = 0;
    memcpy(&bits, &value, sizeof bits);
    return bits;
}

float f32_of_bits(uint32_t bits) {
    float value = 0;
    memcpy(&value, &bits, sizeof value);
    return value;
}

double f64_of_bits(uint64_t bits) {
    double value = 0;
    memcpy(&value, &bits, sizeof value);
    return value;
}

float canonical_f32(float value) {
    return isnan(value) ? f32_of_bits(0x7FC00000U) : value;
}

double canonical_f64(double value) {
    return isnan(value) ? f64_of_bits(0x7FF8000000000000U) : value;
}

uint64_t shift_signed(int64_t value, unsigned count) {
    const uint64_t bits = (uint64_t)value;
    return value < 0 ? ~(~bits >> count) : bits >> count;
}

int64_t clamp_signed(double value, unsigned bits) {
    const double bound = ldexp(1.0, (int)bits - 1); // a power of two, so it is exact
    const int64_t high = INT64_MAX >> (64 - bits);
    if (isnan(value)) {
        return 0;
    }
    if (value >= bound) {
        return high;
    }
    return value <= -bound ? -high - 1 : (int64_t)value;
}

uint64_t clamp_unsigned(double value, unsigned bits) {
    if (isnan(value) || value <= 0.0) {
        return 0;
    }
    return value >= ldexp(1.0, (int)bits) ? UINT64_MAX >> (64 - bits) : (uint64_t)value;
}
