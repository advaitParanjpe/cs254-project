// CMU systolic array model; mirrors hw/rtl/cmu/VX_cmu_array.sv register for
// register (see that file for the interface and timing).

#pragma once

#include "cmu_pe.h"
#include <cstdint>
#include <deque>
#include <vector>

namespace vortex {

class CmuArray {
public:
  struct Inputs {
    bool                  a_valid = false;
    std::vector<uint16_t> a;        // dim fp16 (A row)
    std::vector<uint16_t> w;        // dim fp16 (B row being preloaded)
    bool                  flip = false;
    uint64_t              meta = 0;
  };

  struct Outputs {
    bool                  valid = false;
    std::vector<uint32_t> data;     // dim fp32
    uint64_t              meta = 0;
  };

  explicit CmuArray(uint32_t dim = 16, uint32_t out_delay = 1);

  uint32_t dim() const { return dim_; }
  uint32_t latency() const { return 2 * dim_ - 1 + out_delay_; }

  Outputs outputs() const;
  void tick(const Inputs& in, bool reset = false);

private:
  // Fixed-length delay line; depth 0 passes its input through.
  template <typename T>
  struct Delay {
    std::deque<T> q;
    explicit Delay(size_t depth = 0, T init = T()) : q(depth, init) {}
    T out(const T& in) const { return q.empty() ? in : q.front(); }
    void tick(const T& in) {
      if (!q.empty()) {
        q.pop_front();
        q.push_back(in);
      }
    }
    void fill(const T& v) { for (auto& e : q) e = v; }
  };

  struct Top { uint16_t d = 0; bool prop = false; };
  struct Meta { bool valid = false; uint64_t meta = 0; };

  uint32_t dim_;
  uint32_t out_delay_;
  bool prop_r_ = false;
  std::vector<Delay<uint16_t>> a_skew_;    // per row r, depth r
  std::vector<Delay<Top>>      top_skew_;  // per column c, depth c
  std::vector<CmuPe>           pe_;        // row-major
  std::vector<Delay<uint32_t>> deskew_;    // per column c, depth out_delay + dim-1-c
  Delay<Meta>                  meta_;
};

} // namespace vortex
