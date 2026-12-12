#pragma once
#include <stdint.h>

// Independent write-back owners must not share a 64-byte status cache line.
constexpr uint32_t status_stride = 16;

struct kernel_arg_t {
  uint64_t a, b, c, mirror, roundtrip, status;
  uint32_t m, k, peers;
};
