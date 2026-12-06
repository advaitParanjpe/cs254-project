#include "cmu_pe.h"
#include <rvfloats.h>

namespace vortex {

uint32_t cmu_mac(uint16_t a, uint16_t w, uint32_t c) {
  constexpr uint32_t RNE = 0;
  // fp16 -> fp32 is exact, and an fp16 x fp16 product fits in fp32, so the
  // only rounding is the final one, as in HardFloat's MulAddRecFN.
  uint32_t a32 = rv_htof_s(a, RNE, nullptr);
  uint32_t w32 = rv_htof_s(w, RNE, nullptr);
  return rv_fmadd_s(a32, w32, c, RNE, nullptr);
}

CmuPe::Outputs CmuPe::outputs() const {
  Outputs out;
  out.valid = valid_r_;
  out.a     = a_r_;
  out.b     = cmu_mac(a_r_, prop_r_ ? w2_ : w1_, b_r_);
  out.d     = prop_r_ ? w1_ : w2_;
  out.prop  = prop_r_;
  return out;
}

void CmuPe::tick(const Inputs& in, bool reset) {
  // weight registers use the pre-edge pipeline state
  if (valid_r_) {
    if (prop_r_) {
      w1_ = d_r_;
    } else {
      w2_ = d_r_;
    }
  }
  valid_r_ = reset ? false : in.valid;
  a_r_ = in.a;
  if (in.valid) {
    b_r_    = in.b;
    d_r_    = in.d;
    prop_r_ = in.prop;
  }
}

} // namespace vortex
