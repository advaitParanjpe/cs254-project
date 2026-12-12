// CMU processing element model; mirrors hw/rtl/cmu/VX_cmu_pe.sv.
//
// cmu_mac() is the cell arithmetic (Gemmini FloatArithmetic.mac as Virgo
// configures it): fp16 a and w widened to fp32, one fused multiply-add,
// round-to-nearest-even, RISC-V canonical NaN.
//
// CmuPe is the cycle-level cell, including the mesh pipeline register in
// front of it: outputs() is what the RTL drives between clock edges, tick()
// is one rising edge. See VX_cmu_pe.sv for the port meanings.

#pragma once

#include <cstdint>

namespace vortex {

uint32_t cmu_mac(uint16_t a, uint16_t w, uint32_t c);

class CmuPe {
public:
  struct Inputs {
    bool     valid = false;
    uint16_t a     = 0;
    uint32_t b     = 0;
    uint16_t d     = 0;
    bool     prop  = false;
  };

  struct Outputs {
    bool     valid = false;
    uint16_t a     = 0;
    uint32_t b     = 0;
    uint16_t d     = 0;
    bool     prop  = false;
  };

  Outputs outputs() const;
  void tick(const Inputs& in, bool reset = false);

  uint16_t w1() const { return w1_; }
  uint16_t w2() const { return w2_; }

private:
  // mesh pipeline register
  bool     valid_r_ = false;
  uint16_t a_r_     = 0;
  uint32_t b_r_     = 0;
  uint16_t d_r_     = 0;
  bool     prop_r_  = false;
  // weight registers
  uint16_t w1_ = 0;
  uint16_t w2_ = 0;
};

} // namespace vortex
