#pragma once
#include <stdint.h>

struct kernel_arg_t {
  uint64_t a, b, c, mirror, roundtrip, status;
  uint32_t m, k;
};
