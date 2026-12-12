#include "activation.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

static uint32_t checked = 0;

static bool check(float value) {
  const _Float16 expected = static_cast<_Float16>(value);
  uint16_t bits;
  std::memcpy(&bits, &expected, sizeof(bits));
  const auto actual = fused::half_rne(value);
  const _Float16 relu = static_cast<_Float16>(value > 0.0f ? value : 0.0f);
  uint16_t relu_bits;
  std::memcpy(&relu_bits, &relu, sizeof(relu_bits));
  ++checked;
  if (actual != bits || fused::relu_half(value) != relu_bits) {
    std::fprintf(stderr, "value=%a expected=%04x actual=%04x\n", value, bits, actual);
    return false;
  }
  return true;
}

int main() {
  // Every half encoding, including signed zero, infinities and NaN payloads.
  for (uint32_t bits = 0; bits <= 0xffff; ++bits) {
    const uint16_t word = bits;
    _Float16 half;
    std::memcpy(&half, &word, sizeof(half));
    if (!check(static_cast<float>(half))) return 1;
  }
  // Every positive finite rounding boundary, its neighboring float values,
  // and the corresponding negative values. Include the overflow boundary.
  for (uint16_t bits = 0; bits < 0x7c00; ++bits) {
    _Float16 lo, hi;
    const uint16_t next = bits + 1;
    std::memcpy(&lo, &bits, sizeof(lo));
    std::memcpy(&hi, &next, sizeof(hi));
    const float midpoint = bits == 0x7bff ? 65520.0f
        : (static_cast<float>(lo) + static_cast<float>(hi)) * 0.5f;
    for (float value : {std::nextafter(midpoint, -INFINITY), midpoint,
                       std::nextafter(midpoint, INFINITY)}) {
      if (!check(value) || !check(-value)) return 1;
    }
  }
  // Exercise binary32 subnormals, signaling NaNs and arbitrary mantissas.
  uint32_t state = 0x12345678;
  for (uint32_t i = 0; i < 1000000; ++i) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    float value;
    std::memcpy(&value, &state, sizeof(value));
    if (!check(value)) return 1;
  }
  std::printf("PASSED: %u FP16 conversion checks\n", checked);
}
