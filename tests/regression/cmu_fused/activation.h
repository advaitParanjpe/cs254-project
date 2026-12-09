#pragma once

#include <stdint.h>

namespace fused {

// IEEE binary32 -> binary16, round to nearest, ties to even. Returning bits
// avoids a call to the target's general-purpose __truncsfhf2 runtime routine.
// The host reference deliberately continues to use the native _Float16 cast.
inline uint16_t half_rne(float value) {
  uint32_t bits;
  __builtin_memcpy(&bits, &value, sizeof(bits));
  const uint32_t sign = (bits >> 16) & 0x8000;
  const uint32_t magnitude = bits & 0x7fffffff;
  if (magnitude >= 0x38800000 && magnitude < 0x47800000) {
    return sign | ((magnitude + 0xfff + ((magnitude >> 13) & 1)
                    - 0x38000000) >> 13);
  }
  if (magnitude < 0x33000000) {
    return sign;
  }
  if (magnitude < 0x38800000) {
    const uint32_t mantissa = (magnitude & 0x7fffff) | 0x800000;
    const uint32_t shift = 126 - (magnitude >> 23);
    return sign | ((mantissa + ((1u << (shift - 1)) - 1)
                    + ((mantissa >> shift) & 1)) >> shift);
  }
  if (magnitude > 0x7f800000) {
    return sign | 0x7c00 | ((magnitude & 0x7fffff) >> 13) | 0x200;
  }
  return sign | 0x7c00;
}

inline uint16_t relu_half(float value) {
  return half_rne(value > 0.0f ? value : 0.0f);
}

} // namespace fused
