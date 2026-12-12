#include "cmu_array.h"

namespace vortex {

CmuArray::CmuArray(uint32_t dim, uint32_t out_delay)
  : dim_(dim)
  , out_delay_(out_delay)
  , pe_(dim * dim)
  , meta_(2 * dim - 1 + out_delay) {
  for (uint32_t i = 0; i < dim; ++i) {
    a_skew_.emplace_back(i);
    top_skew_.emplace_back(i);
    deskew_.emplace_back(out_delay + dim - 1 - i);
  }
}

CmuArray::Outputs CmuArray::outputs() const {
  Outputs o;
  auto m = meta_.out(Meta{});
  o.valid = m.valid;
  o.meta = m.meta;
  o.data.resize(dim_);
  for (uint32_t c = 0; c < dim_; ++c) {
    o.data[c] = deskew_[c].out(0);   // depth >= 1, so this is the register
  }
  return o;
}

void CmuArray::tick(const Inputs& in, bool reset) {
  const uint32_t n = dim_;
  const bool prop_now = prop_r_ ^ in.flip;

  // Pre-edge values on every wire.
  std::vector<uint16_t> a_edge(n);
  std::vector<Top> top_edge(n);
  for (uint32_t r = 0; r < n; ++r) {
    a_edge[r] = a_skew_[r].out(in.a_valid ? in.a[r] : 0);
  }
  for (uint32_t c = 0; c < n; ++c) {
    top_edge[c] = top_skew_[c].out(Top{in.w[c], prop_now});
  }
  std::vector<CmuPe::Outputs> po(n * n);
  for (uint32_t i = 0; i < n * n; ++i) {
    po[i] = pe_[i].outputs();
  }

  // Edge: cells, then the registers around the mesh.
  for (uint32_t r = 0; r < n; ++r) {
    for (uint32_t c = 0; c < n; ++c) {
      CmuPe::Inputs pi;
      pi.a = (c == 0) ? a_edge[r] : po[r * n + c - 1].a;
      if (r == 0) {
        pi.valid = true;
        pi.b = 0;
        pi.d = top_edge[c].d;
        pi.prop = top_edge[c].prop;
      } else {
        const auto& up = po[(r - 1) * n + c];
        pi.valid = up.valid;
        pi.b = up.b;
        pi.d = up.d;
        pi.prop = up.prop;
      }
      pe_[r * n + c].tick(pi, reset);
    }
  }
  for (uint32_t r = 0; r < n; ++r) {
    a_skew_[r].tick(in.a_valid ? in.a[r] : 0);
  }
  for (uint32_t c = 0; c < n; ++c) {
    top_skew_[c].tick(Top{in.w[c], prop_now});
    deskew_[c].tick(po[(n - 1) * n + c].b);
  }
  meta_.tick(Meta{in.a_valid, in.meta});
  if (reset) {
    meta_.fill(Meta{false, 0});   // only the valid bit is reset in RTL;
                                  // the test never reads meta while !valid
    prop_r_ = false;
  } else {
    prop_r_ = prop_now;
  }
}

} // namespace vortex
